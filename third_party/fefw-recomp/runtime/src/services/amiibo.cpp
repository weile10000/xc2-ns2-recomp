// SPDX-License-Identifier: GPL-3.0-or-later
#include "amiibo.h"

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}

#pragma comment(lib, "hid")
#pragma comment(lib, "setupapi")

namespace nxrt::services::amiibo {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// Switch Bluetooth HID / NFC MCU packet format:
// https://github.com/dekuNukem/Nintendo_Switch_Reverse_Engineering/issues/49
constexpr auto kBluetoothHid = L"{00001124-0000-1000-8000-00805f9b34fb}";
constexpr size_t kMcuReportOffset = 49;
using Report = std::array<uint8_t, 512>;
using Output = std::array<uint8_t, 49>;

uint8_t crc8(std::span<const uint8_t> bytes) {
    uint8_t crc = 0;
    for (auto byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            crc = static_cast<uint8_t>((crc << 1) ^ ((crc & 0x80) ? 7 : 0));
        }
    }
    return crc;
}

class Controller {
public:
    explicit Controller(const std::wstring& path)
        : handle_(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED, nullptr)),
          event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        if (handle_ == INVALID_HANDLE_VALUE) return;
        PHIDP_PREPARSED_DATA preparsed = nullptr;
        if (!HidD_GetPreparsedData(handle_, &preparsed)) return;
        HIDP_CAPS caps{};
        if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS) {
            input_size_ = caps.InputReportByteLength;
            output_.resize(caps.OutputReportByteLength);
        }
        HidD_FreePreparsedData(preparsed);
    }

    ~Controller() {
        if (changed_mode_) {
            nfc(2);
            subcommand(0x22, 0, {}, 250ms);
            subcommand(3, 0x30, {}, 250ms);
        }
        if (event_) CloseHandle(event_);
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    }

    bool ready() const {
        return event_ && input_size_ >= 362 && input_size_ <= Report{}.size()
            && output_.size() >= Output{}.size();
    }

    bool enable(std::stop_token stop) {
        changed_mode_ = true;
        if (!subcommand(3, 0x31, stop) || !subcommand(0x22, 0, stop)) return false;
        // The Pro Controller can retain its previous NFC session across scans.
        std::this_thread::sleep_for(350ms);
        if (!subcommand(0x22, 1, stop) || !wait_mode(1, stop)) return false;
        std::array<uint8_t, 38> config{0x21, 0, 4};
        config.back() = crc8(std::span(config).subspan(1, 36));
        if (!subcommand(0x21, config, stop) || !wait_mode(4, stop)) return false;
        if (!wait_nfc(0, stop, 5s)) return false;
        constexpr std::array<uint8_t, 5> polling{0, 0, 0, 0x2c, 1};
        return nfc(1, polling);
    }

    std::optional<Tag> read_tag(std::stop_token stop) {
        auto deadline = Clock::now() + 45s;
        while (!stop.stop_requested() && Clock::now() < deadline) {
            if (!nfc(4)) break;
            auto reply = wait_report(0x31, stop, 100ms, [](const Report& report) {
                return report[49] == 0x2a && report[62] == 2 && report[64] == 7
                    && (report[56] == 4 || report[56] == 9);
            });
            if (reply) {
                if (auto tag = read_pages(stop)) {
                    // UID in the page image skips the first BCC byte.
                    constexpr std::array<size_t, 7> uid_offsets{0, 1, 2, 4, 5, 6, 7};
                    for (size_t i = 0; i < uid_offsets.size(); ++i) {
                        if ((*tag)[uid_offsets[i]] != (*reply)[65 + i]) return {};
                    }
                    return tag;
                }
                break;
            }
            if (io_failed_) break;
        }
        return {};
    }

private:
    bool io(bool write, uint8_t* data, DWORD length, DWORD timeout) {
        OVERLAPPED pending{};
        pending.hEvent = event_;
        ResetEvent(event_);
        DWORD transferred = 0;
        const BOOL immediate = write ? WriteFile(handle_, data, length, &transferred, &pending)
                                     : ReadFile(handle_, data, length, &transferred, &pending);
        if (!immediate) {
            if (GetLastError() != ERROR_IO_PENDING) {
                io_failed_ = true;
                return false;
            }
            if (WaitForSingleObject(event_, timeout) != WAIT_OBJECT_0) {
                CancelIoEx(handle_, &pending);
                GetOverlappedResult(handle_, &pending, &transferred, TRUE);
                return false;
            }
            if (!GetOverlappedResult(handle_, &pending, &transferred, FALSE)) {
                io_failed_ = true;
                return false;
            }
        }
        return transferred == length;
    }

    bool send(uint8_t report, uint8_t command, std::span<const uint8_t> data = {}) {
        std::fill(output_.begin(), output_.end(), 0);
        output_[0] = report;
        output_[1] = counter_++ & 15;
        output_[10] = command;
        std::copy(data.begin(), data.end(), output_.begin() + 11);
        return io(true, output_.data(), static_cast<DWORD>(output_.size()), 100);
    }

    template <typename Predicate>
    std::optional<Report> wait_report(uint8_t kind, std::stop_token stop,
                                      std::chrono::milliseconds timeout, Predicate accepts) {
        const auto deadline = Clock::now() + timeout;
        while (!stop.stop_requested() && !io_failed_ && Clock::now() < deadline) {
            Report report{};
            if (io(false, report.data(), input_size_, 40) && report[0] == kind && accepts(report)) {
                return report;
            }
        }
        return {};
    }

    bool subcommand(uint8_t command, std::span<const uint8_t> data, std::stop_token stop,
                    std::chrono::milliseconds timeout = 1s) {
        if (stop.stop_requested() || !send(1, command, data)) return false;
        auto reply = wait_report(0x21, stop, timeout, [command](const Report& report) {
            return report[14] == command;
        });
        return reply && ((*reply)[13] & 0x80);
    }

    bool subcommand(uint8_t command, uint8_t value, std::stop_token stop,
                    std::chrono::milliseconds timeout = 1s) {
        return subcommand(command, std::span(&value, 1), stop, timeout);
    }

    bool nfc(uint8_t command, std::span<const uint8_t> payload = {}, uint8_t packet = 0) {
        std::array<uint8_t, 38> data{command, 0, packet, 8, static_cast<uint8_t>(payload.size())};
        std::copy(payload.begin(), payload.end(), data.begin() + 5);
        data[36] = crc8(std::span(data).first(36));
        return send(0x11, 2, data);
    }

    template <typename Send, typename Predicate>
    std::optional<Report> query(Send send_query, Predicate accepts, std::stop_token stop,
                                std::chrono::milliseconds timeout) {
        const auto deadline = Clock::now() + timeout;
        while (!stop.stop_requested() && Clock::now() < deadline && send_query()) {
            if (auto reply = wait_report(0x31, stop, 100ms, accepts)) return reply;
            if (io_failed_) break;
        }
        return {};
    }

    bool wait_mode(uint8_t mode, std::stop_token stop) {
        return query([this] { return send(0x11, 1); }, [mode](const Report& report) {
            return report[49] == 1 && report[56] == mode;
        }, stop, 3s).has_value();
    }

    bool wait_nfc(uint8_t status, std::stop_token stop, std::chrono::milliseconds timeout) {
        return query([this] { return nfc(4); }, [status](const Report& report) {
            return report[49] == 0x2a && report[50] == 0 && report[51] == 5
                && report[55] == 0x31 && report[56] == status;
        }, stop, timeout).has_value();
    }

    std::optional<Tag> read_pages(std::stop_token stop) {
        // Read the 135 four-byte pages in three ranges (00-3b, 3c-77, 78-86).
        constexpr std::array<uint8_t, 19> read{0xd0, 7, 0, 0, 0, 0, 0, 0, 0, 1,
                                               3, 0, 0x3b, 0x3c, 0x77, 0x78, 0x86, 0, 0};
        if (!nfc(6, read)) return {};
        Tag tag{};
        size_t copied = 0;
        for (uint8_t packet = 0; packet < 2; ++packet) {
            auto reply = query([this, packet] { return nfc(4, {}, packet); },
                [packet](const Report& report) {
                    return (report[49] == 0x3a && report[51] == 7 && report[52] == packet + 1)
                        || (report[49] == 0x2a && report[56] == 7);
                }, stop, 2s);
            if (!reply || (*reply)[49] != 0x3a) return {};
            const auto payload = static_cast<size_t>(((*reply)[54] << 8 | (*reply)[55]) & 0x7ff);
            const size_t header = packet == 0 ? 60 : 0;
            constexpr size_t payload_offset = kMcuReportOffset + 7;
            if (payload <= header || payload_offset + payload >= input_size_
                || payload - header > tag.size() - copied) return {};
            std::copy_n(reply->begin() + payload_offset + header, payload - header, tag.begin() + copied);
            copied += payload - header;
        }
        if (copied != tag.size() || tag[0x10] != 0xa5 || tag[0x5b] != 2) return {};
        return tag;
    }

    HANDLE handle_;
    HANDLE event_;
    USHORT input_size_ = 0;
    std::vector<uint8_t> output_;
    uint8_t counter_ = 0;
    bool changed_mode_ = false;
    bool io_failed_ = false;
};

} // namespace

std::wstring find_controller() {
    GUID hid_class{};
    HidD_GetHidGuid(&hid_class);
    HDEVINFO devices = SetupDiGetClassDevsW(&hid_class, nullptr, nullptr,
                                            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE) return {};
    std::wstring match;
    SP_DEVICE_INTERFACE_DATA interface_data{};
    interface_data.cbSize = sizeof(interface_data);
    for (DWORD index = 0; SetupDiEnumDeviceInterfaces(devices, nullptr, &hid_class, index, &interface_data); ++index) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(devices, &interface_data, nullptr, 0, &size, nullptr);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<uint8_t> storage(size);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(devices, &interface_data, detail, size, nullptr, nullptr)) continue;
        // The BTHENUM HID interface includes the Bluetooth Classic HID service GUID.
        if (!std::wcsstr(detail->DevicePath, kBluetoothHid)) continue;
        HANDLE device = CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
        if (device == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof(attributes);
        const bool pro = HidD_GetAttributes(device, &attributes)
            && attributes.VendorID == 0x057e && attributes.ProductID == 0x2009;
        CloseHandle(device);
        if (!pro) continue;
        if (!match.empty()) {
            match.clear();
            break;
        }
        match = detail->DevicePath;
    }
    SetupDiDestroyDeviceInfoList(devices);
    return match;
}

std::optional<Tag> scan(const std::wstring& path, std::stop_token stop) {
    static std::mutex scan_mutex;
    std::unique_lock lock(scan_mutex, std::try_to_lock);
    if (!lock || stop.stop_requested()) return {};
    Controller controller(path);
    if (!controller.ready() || !controller.enable(stop)) return {};
    return controller.read_tag(stop);
}

} // namespace nxrt::services::amiibo
