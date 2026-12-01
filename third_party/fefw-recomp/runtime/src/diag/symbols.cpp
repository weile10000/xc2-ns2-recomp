// SPDX-License-Identifier: GPL-3.0-or-later
// Host-code symbolisation from the MSVC-format linker maps that lld-link writes next to a binary (/MAP). Reads the
// "Publics by Value" and "Static symbols" entries, undecorates the MSVC names with dbghelp and resolves a host address
// to the nearest preceding symbol. Two maps are read: the main exe's, when its link produced one, and the map of the
// module this code is in - the release build's runtime lives in xc2_rt.dll and Zig gives its exe no map at all
// (HANDOVER 541). Any other module is reported by name and offset.
#include "nxrt/symbols.h"

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string_view>
#include <vector>

#pragma comment(lib, "dbghelp.lib")

namespace nxrt {
namespace {

constexpr uint64_t kDefaultPreferredBase = 0x140000000ull;  // MSVC default exe base, used when the map has no such line
constexpr uint64_t kMaxSymbolDistance = 1ull << 20;          // a symbol start further back than 1 MiB is not used
constexpr size_t kMaxDescribeName = 120;

struct Entry {
    uint64_t rva;      // relative to the image base the map was written for
    std::string name;  // undecorated when dbghelp could do it, otherwise the raw name
};

struct Table {
    std::vector<Entry> entries;  // sorted by rva
};

// Copy-on-write: a load builds a new table and swaps the pointer; readers keep the table they copied.
std::shared_mutex g_table_mu;
std::shared_ptr<const Table> g_table = std::make_shared<Table>();
// dbghelp is not thread safe.
std::mutex g_dbghelp_mu;

std::shared_ptr<const Table> current_table() {
    std::shared_lock lk(g_table_mu);
    return g_table;
}

void install_table(std::shared_ptr<const Table> t) {
    std::unique_lock lk(g_table_mu);
    g_table = std::move(t);
}

// One map per module, for the modules the main exe's map cannot describe. The release split keeps the runtime in
// xc2_rt.dll, so a frozen frame reads "xc2_rt.dll+0x1a2b" until that DLL's own map is loaded - and the exe has no map to
// fall back on. Keyed by load address, which is what a module handle is.
struct Image {
    uintptr_t base = 0;
    std::string module;  // file name, for the report
    std::string path;    // the map file that was read ("" when the text came from a test)
    std::shared_ptr<const Table> table;
};

using Images = std::vector<Image>;

std::shared_mutex g_images_mu;
std::shared_ptr<const Images> g_images = std::make_shared<Images>();

std::shared_ptr<const Images> current_images() {
    std::shared_lock lk(g_images_mu);
    return g_images;
}

// Copy-on-write like the tables: a load replaces the whole vector, a reader keeps the one it copied. A null/empty table
// removes the module's entry, which is how a failed reload puts the frames back to module+offset. The copy is made under
// the write lock, so two loads cannot each build on the same old vector and lose one another's entry.
void install_image(uintptr_t base, std::string module, std::string path, std::shared_ptr<const Table> table) {
    std::unique_lock lk(g_images_mu);
    auto next = std::make_shared<Images>(*g_images);
    next->erase(std::remove_if(next->begin(), next->end(), [base](const Image& i) { return i.base == base; }), next->end());
    if (table && !table->entries.empty()) next->push_back({base, std::move(module), std::move(path), std::move(table)});
    g_images = std::move(next);
}

// The table that describes the module at `module_base`: the main exe's, or one loaded for another module. Null when the
// module has no map - the caller then reports the name and the offset and nothing more.
std::shared_ptr<const Table> table_for(uintptr_t module_base) {
    if (module_base == reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr))) return current_table();
    const auto imgs = current_images();
    for (const auto& im : *imgs) {
        if (im.base == module_base) return im.table;
    }
    return {};
}

// Guest names: the sidecar (tools/build/guest-symbols.ps1) gives each "f_<guest VA>" entry of the map the name the
// lift knew, so a dump reads "subsdk0!movie::MediaDecoder::Stop+0x12" instead of "f_760001be70". Keyed by guest VA
// because that is the number the lifted function name carries, so one table covers every module wherever it was
// placed in the address space.
struct GuestEntry {
    uint64_t addr = 0;  // guest virtual address
    std::string module;
    std::string name;
};

struct GuestTable {
    std::vector<GuestEntry> entries;  // sorted by addr
};

std::shared_mutex g_guest_mu;
std::shared_ptr<const GuestTable> g_guest = std::make_shared<GuestTable>();

std::shared_ptr<const GuestTable> current_guest() {
    std::shared_lock lk(g_guest_mu);
    return g_guest;
}

void install_guest(std::shared_ptr<const GuestTable> t) {
    std::unique_lock lk(g_guest_mu);
    g_guest = std::move(t);
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

struct Token {
    size_t pos;
    size_t len;
};

std::vector<Token> tokenize(std::string_view line) {
    std::vector<Token> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && is_space(line[i])) ++i;
        size_t start = i;
        while (i < line.size() && !is_space(line[i])) ++i;
        if (i > start) out.push_back({start, i - start});
    }
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_space(s.back())) s.remove_suffix(1);
    return s;
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parse_hex(std::string_view s, uint64_t& out) {
    if (s.empty() || s.size() > 16) return false;
    uint64_t v = 0;
    for (char c : s) {
        int d = hex_value(c);
        if (d < 0) return false;
        v = (v << 4) | static_cast<uint64_t>(d);
    }
    out = v;
    return true;
}

// "XXXX:XXXXXXXX" as written in the map (segment:offset).
bool parse_seg_off(std::string_view s, unsigned& seg) {
    if (s.size() != 13 || s[4] != ':') return false;
    uint64_t seg64 = 0, off = 0;
    if (!parse_hex(s.substr(0, 4), seg64) || !parse_hex(s.substr(5, 8), off)) return false;
    seg = static_cast<unsigned>(seg64);
    return true;
}

std::string undecorate(const std::string& raw) {
    if (raw.size() < 2 || raw[0] != '?') return raw;
    constexpr DWORD kFlags = UNDNAME_NO_ACCESS_SPECIFIERS | UNDNAME_NO_MEMBER_TYPE | UNDNAME_NO_ALLOCATION_LANGUAGE;
    char buf[4096];
    std::lock_guard lk(g_dbghelp_mu);
    DWORD n = UnDecorateSymbolName(raw.c_str(), buf, sizeof buf, kFlags);
    if (n == 0) return raw;
    buf[sizeof buf - 1] = '\0';
    return buf;
}

struct RawSymbol {
    unsigned seg;
    uint64_t abs;  // the Rva+Base column as written (runtime address at the preferred base)
    std::string name;
};

struct ParsedMap {
    uint64_t preferred = kDefaultPreferredBase;
    bool have_sections = false;
    std::map<unsigned, std::string> seg_class;  // segment number -> class (CODE, DATA, ...), from the section table
    std::vector<RawSymbol> raw;
};

// One line of the symbol tables: "<seg>:<off>  <name...>  <16 hex Rva+Base>  <Lib:Object>". Section-table rows
// ("<seg>:<off>  <len>H  <section>  <class>") are recorded in pm.seg_class. Anything else is ignored.
void parse_line(std::string_view line, ParsedMap& pm) {
    auto toks = tokenize(line);
    if (toks.size() < 4) return;
    auto tok = [&](size_t k) { return line.substr(toks[k].pos, toks[k].len); };
    unsigned seg = 0;
    if (!parse_seg_off(tok(0), seg)) return;
    const size_t n = toks.size();

    uint64_t abs = 0;
    if (tok(n - 2).size() == 16 && parse_hex(tok(n - 2), abs)) {
        size_t name_begin = toks[0].pos + toks[0].len;
        size_t name_end = toks[n - 2].pos;
        std::string_view name = trim(line.substr(name_begin, name_end - name_begin));
        if (name.empty()) return;
        pm.raw.push_back({seg, abs, std::string(name)});
        return;
    }

    uint64_t len = 0;
    if (n == 4 && tok(1).size() == 9 && tok(1)[8] == 'H' && parse_hex(tok(1).substr(0, 8), len)) {
        pm.seg_class[seg] = std::string(tok(3));
        pm.have_sections = true;
    }
}

ParsedMap parse_map_text(std::string_view text) {
    ParsedMap pm;
    constexpr std::string_view kPref = "Preferred load address is ";
    if (size_t p = text.find(kPref); p != std::string_view::npos) {
        uint64_t v = 0;
        size_t i = p + kPref.size(), digits = 0;
        while (i < text.size() && digits < 16 && hex_value(text[i]) >= 0) {
            v = (v << 4) | static_cast<uint64_t>(hex_value(text[i]));
            ++i;
            ++digits;
        }
        if (digits) pm.preferred = v;
    }
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        parse_line(text.substr(pos, eol - pos), pm);
        pos = eol + 1;
    }
    return pm;
}

std::shared_ptr<Table> build_table(const ParsedMap& pm) {
    auto t = std::make_shared<Table>();
    for (const auto& r : pm.raw) {
        if (r.seg == 0) continue;  // absolute / linker-defined
        if (pm.have_sections) {
            auto it = pm.seg_class.find(r.seg);
            if (it == pm.seg_class.end() || it->second != "CODE") continue;  // not in the executable image
        }
        if (r.abs < pm.preferred) continue;
        uint64_t rva = r.abs - pm.preferred;
        if (rva == 0) continue;
        t->entries.push_back({rva, undecorate(r.name)});
    }
    std::sort(t->entries.begin(), t->entries.end(),
              [](const Entry& a, const Entry& b) { return a.rva < b.rva; });
    return t;
}

// The name the map gives a lifted function: "f_" followed by its guest virtual address in hex.
bool parse_lifted_name(std::string_view name, uint64_t& guest_va) {
    if (name.size() < 3 || name[0] != 'f' || name[1] != '_') return false;
    return parse_hex(name.substr(2), guest_va);
}

const GuestEntry* guest_exact(const GuestTable& t, uint64_t addr) {
    auto it = std::lower_bound(t.entries.begin(), t.entries.end(), addr,
                               [](const GuestEntry& e, uint64_t v) { return e.addr < v; });
    return it != t.entries.end() && it->addr == addr ? &*it : nullptr;
}

// "<path with another extension>", the dot being the file name's and not a directory's.
std::string replace_extension(const std::string& path, const char* ext) {
    const size_t slash = path.find_last_of("\\/");
    const size_t dot = path.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) return path.substr(0, dot) + ext;
    return path + ext;
}

// "<map path with .names instead of the extension>": the sidecar sits next to the map the runtime was given.
std::string names_path_for_map(const std::string& map_path) { return replace_extension(map_path, ".names"); }

// A map of a build whose sidecar is missing keeps the f_<VA> names: the dump is then exactly what it was before,
// never worse. Renaming is idempotent - a name that no longer starts with f_ is left alone.
void apply_guest_names(Table& t) {
    const auto g = current_guest();
    if (g->entries.empty()) return;
    for (auto& e : t.entries) {
        uint64_t va = 0;
        if (!parse_lifted_name(e.name, va)) continue;
        if (const GuestEntry* hit = guest_exact(*g, va)) e.name = hit->module + "!" + hit->name;
    }
}

// A parsed map with the guest names applied: the one way text becomes a table, for the exe and for a module alike.
std::shared_ptr<Table> table_from_text(const std::string& text) {
    auto t = build_table(parse_map_text(text));
    apply_guest_names(*t);
    return t;
}

std::string module_path(HMODULE mod) {
    char buf[1024];
    const DWORD n = GetModuleFileNameA(mod, buf, sizeof buf);
    return n == 0 || n >= sizeof buf ? std::string() : std::string(buf, n);
}

std::string file_name_of(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// <module path with .map instead of the extension>
std::string map_path_for_module(HMODULE mod) {
    const std::string p = module_path(mod);
    return p.empty() ? std::string() : replace_extension(p, ".map");
}

std::string default_map_path() { return map_path_for_module(GetModuleHandleA(nullptr)); }

std::string hex64(uint64_t v) {
    char b[32];
    std::snprintf(b, sizeof b, "%llx", static_cast<unsigned long long>(v));
    return b;
}

}  // namespace

namespace {

std::mutex g_path_mu;
std::string g_loaded_path;

bool read_file(const std::string& path, std::string& text) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    text.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return true;
}

// The path the linker recorded for a module's PDB (CodeView record in the debug directory), with .map as the extension:
// the build folder, where the map sits, when the binary was copied somewhere else (the play folder) without it. Empty when
// there is none (the package flavour links with /PDBALTPATH:pkp.pdb: a bare name, which the caller resolves against the
// exe folder anyway).
std::string map_path_from_debug_directory(HMODULE mod) {
    const auto* base = reinterpret_cast<const unsigned char*>(mod);
    if (!base) return {};
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return {};
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return {};
    const IMAGE_DATA_DIRECTORY& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    if (!dd.VirtualAddress || dd.Size < sizeof(IMAGE_DEBUG_DIRECTORY)) return {};
    const auto* dir = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(base + dd.VirtualAddress);
    for (size_t i = 0; i < dd.Size / sizeof(IMAGE_DEBUG_DIRECTORY); ++i) {
        if (dir[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW || dir[i].SizeOfData < 25 || !dir[i].AddressOfRawData) continue;
        const unsigned char* cv = base + dir[i].AddressOfRawData;
        if (std::memcmp(cv, "RSDS", 4) != 0) continue;
        const size_t maxlen = dir[i].SizeOfData - 24;
        std::string pdb(reinterpret_cast<const char*>(cv + 24), strnlen(reinterpret_cast<const char*>(cv + 24), maxlen));
        size_t slash = pdb.find_last_of("\\/");
        size_t dot = pdb.find_last_of('.');
        if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
        return pdb.substr(0, dot) + ".map";
    }
    return {};
}

// "Timestamp is XXXXXXXX" of a map against a module's header: the map belongs to this build of that module. A map from
// an older link has the same section names and plausible-looking addresses, so this is the only thing standing between a
// dump and a confidently wrong function name (measured 2026-12-01: a five-day-old xc2_rt.map beside a fresh DLL).
bool map_matches_module(const std::string& text, HMODULE mod) {
    constexpr std::string_view kTs = "Timestamp is ";
    const size_t p = text.find(kTs);
    if (p == std::string::npos || p > 4096) return false;
    uint64_t v = 0;
    size_t i = p + kTs.size(), digits = 0;
    while (i < text.size() && digits < 8 && hex_value(text[i]) >= 0) {
        v = (v << 4) | static_cast<uint64_t>(hex_value(text[i]));
        ++i;
        ++digits;
    }
    const auto* base = reinterpret_cast<const unsigned char*>(mod);
    if (!base) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    return digits == 8 && v == nt->FileHeader.TimeDateStamp;
}

// Defined below, once symbols_load_image_map exists: the map of the module this code is in, when that is not the exe.
size_t load_self_image_map();

}  // namespace

size_t symbols_load_map(const char* map_path) {
    const bool explicit_path = map_path && *map_path;
    std::string path = explicit_path ? std::string(map_path) : default_map_path();
    std::string text;
    bool found = read_file(path, text);
    if (found && !explicit_path && !map_matches_module(text, GetModuleHandleA(nullptr))) {
        // A map beside the exe that belongs to another build names the wrong functions, which is worse than no names.
        text.clear();
        found = false;
    }
    if (!found && !explicit_path) {
        // not next to the exe: the folder its PDB was written to (the build folder); only a map of this very build is used
        const std::string alt = map_path_from_debug_directory(GetModuleHandleA(nullptr));
        if (!alt.empty() && alt != path && read_file(alt, text) &&
            map_matches_module(text, GetModuleHandleA(nullptr))) {
            found = true;
            path = alt;
        } else {
            text.clear();
        }
    }
    size_t total = 0;
    if (!found) {
        install_table(std::make_shared<Table>());
        std::lock_guard<std::mutex> lk(g_path_mu);
        g_loaded_path.clear();
    } else {
        {
            std::lock_guard<std::mutex> lk(g_path_mu);
            g_loaded_path = path;
        }
        // The guest names live next to the map, and the rename below reads that table: load it first.
        symbols_load_guest_names(names_path_for_map(path).c_str());
        total = symbols_load_map_text(text);
    }
    if (explicit_path) return total;  // the caller named one file: that file, nothing else
    // The runtime may live in a DLL of its own (the release split). Zig gives that exe no map at all, so the DLL's map is
    // the only table that can name the frames a freeze dump is full of.
    total += load_self_image_map();
    // Guest names need no map at all: the release exe has none, and <exe>.names still sits beside it. Without this a
    // package dump keeps f_<VA> for every lifted frame (measured 2026-12-01: "last guest function f_71007eede0").
    if (symbols_guest_count() == 0) symbols_load_guest_names(nullptr);
    return total;
}

std::string symbols_map_path() {
    std::lock_guard<std::mutex> lk(g_path_mu);
    return g_loaded_path;
}

size_t symbols_load_map_text(const std::string& text) {
    auto t = table_from_text(text);
    const size_t n = t->entries.size();
    install_table(std::move(t));
    return n;
}

size_t symbols_count() { return current_table()->entries.size(); }

size_t symbols_load_image_map(void* module, const char* map_path) {
    const HMODULE mod = static_cast<HMODULE>(module);
    if (!mod) return 0;
    const std::string path = map_path && *map_path ? std::string(map_path) : map_path_for_module(mod);
    std::string text;
    if (path.empty() || !read_file(path, text) || !map_matches_module(text, mod)) {
        install_image(reinterpret_cast<uintptr_t>(mod), {}, {}, nullptr);
        return 0;
    }
    auto t = table_from_text(text);
    const size_t n = t->entries.size();
    install_image(reinterpret_cast<uintptr_t>(mod), file_name_of(module_path(mod)), path, n ? t : nullptr);
    return n;
}

size_t symbols_load_image_map_text(void* module, const std::string& text) {
    const HMODULE mod = static_cast<HMODULE>(module);
    if (!mod) return 0;
    if (text.empty()) {
        install_image(reinterpret_cast<uintptr_t>(mod), {}, {}, nullptr);
        return 0;
    }
    auto t = table_from_text(text);
    const size_t n = t->entries.size();
    install_image(reinterpret_cast<uintptr_t>(mod), file_name_of(module_path(mod)), {}, n ? t : nullptr);
    return n;
}

size_t symbols_image_count() { return current_images()->size(); }

namespace {

size_t load_self_image_map() {
    HMODULE self = nullptr;
    const uintptr_t probe = reinterpret_cast<uintptr_t>(&symbols_load_map);
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(probe), &self) ||
        !self) {
        return 0;
    }
    if (self == GetModuleHandleA(nullptr)) return 0;  // the monolithic build: the exe's own map already covers it
    const std::string beside = map_path_for_module(self);
    if (!beside.empty()) {
        const size_t n = symbols_load_image_map(self, beside.c_str());
        if (n) return n;
    }
    // Not beside it (a play folder the DLL was copied into): the folder its PDB was written to, same build only.
    const std::string alt = map_path_from_debug_directory(self);
    if (alt.empty() || alt == beside) return 0;
    return symbols_load_image_map(self, alt.c_str());
}

}  // namespace

std::string symbols_maps_report() {
    std::string out;
    auto add = [&out](const std::string& name, size_t n, const std::string& from) {
        if (!out.empty()) out += "; ";
        out += name + ": " + std::to_string(n) + " symbols from " + from;
    };
    if (const auto exe_table = current_table(); !exe_table->entries.empty()) {
        const std::string from = symbols_map_path();
        add(file_name_of(module_path(GetModuleHandleA(nullptr))), exe_table->entries.size(),
            from.empty() ? std::string("(map text)") : from);
    }
    for (const auto& im : *current_images()) {
        add(im.module, im.table->entries.size(), im.path.empty() ? std::string("(map text)") : im.path);
    }
    return out;
}

std::string symbols_self_check() {
    // A function that is certainly in this module: its address cannot be optimised away, and the map of this module either
    // names it or the maps are not usable for this build.
    const uint64_t addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&symbols_load_map));
    return symbols_describe(addr);
}

// One line per symbol, ascending address: 0x<guest VA> TAB <module> TAB <name>. '#' starts a comment line.
size_t symbols_load_guest_names_text(const std::string& text) {
    auto t = std::make_shared<GuestTable>();
    const std::string_view all(text);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string_view line = trim(all.substr(pos, eol - pos));
        pos = eol + 1;
        if (line.empty() || line.front() == '#') continue;
        const size_t t1 = line.find('\t');
        if (t1 == std::string_view::npos) continue;
        const size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string_view::npos) continue;
        std::string_view addr = line.substr(0, t1);
        if (addr.size() > 2 && addr[0] == '0' && (addr[1] == 'x' || addr[1] == 'X')) addr.remove_prefix(2);
        uint64_t va = 0;
        if (!parse_hex(addr, va)) continue;
        const std::string_view module = line.substr(t1 + 1, t2 - t1 - 1);
        const std::string_view name = line.substr(t2 + 1);
        if (name.empty()) continue;
        t->entries.push_back({va, std::string(module), std::string(name)});
    }
    std::sort(t->entries.begin(), t->entries.end(),
              [](const GuestEntry& a, const GuestEntry& b) { return a.addr < b.addr; });
    const size_t n = t->entries.size();
    install_guest(std::move(t));
    return n;
}

size_t symbols_load_guest_names(const char* names_path) {
    const std::string path = names_path && *names_path ? std::string(names_path) : names_path_for_map(default_map_path());
    std::string text;
    if (!read_file(path, text)) {
        install_guest(std::make_shared<GuestTable>());
        return 0;
    }
    return symbols_load_guest_names_text(text);
}

size_t symbols_guest_count() { return current_guest()->entries.size(); }

std::string symbols_describe_guest(uint64_t guest_addr) {
    // Exact, not nearest-preceding: the caller (guest_function_of) hands over a lifted function's start address, and
    // only the exported symbols are named. A nearest match would put a name on every unexported function that sits
    // between two exports - measured 2026-11-22, "subsdk3!opus_multistream_encoder_destroy+0xa5a0" was a 42 KiB
    // guess. An unnamed function keeps the map's own f_<VA>, which is true.
    const auto t = current_guest();
    if (const GuestEntry* hit = guest_exact(*t, guest_addr)) return hit->module + "!" + hit->name;
    return "f_" + hex64(guest_addr);
}

SymbolInfo symbols_lookup(uint64_t host_addr) {
    SymbolInfo info;
    HMODULE mod = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(static_cast<uintptr_t>(host_addr)), &mod) ||
        mod == nullptr) {
        info.module = "?";
        info.offset = host_addr;
        return info;
    }

    char path[1024];
    DWORD n = GetModuleFileNameA(mod, path, sizeof path);
    std::string full = n ? std::string(path, n) : std::string();
    size_t slash = full.find_last_of("\\/");
    info.module = slash == std::string::npos ? full : full.substr(slash + 1);
    if (info.module.empty()) info.module = "?";

    const uint64_t base = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(mod));
    info.offset = host_addr - base;
    const auto table = table_for(reinterpret_cast<uintptr_t>(mod));
    if (!table) return info;  // no map for this module: the name and the offset are all there is

    const auto& es = table->entries;
    auto it = std::upper_bound(es.begin(), es.end(), info.offset,
                               [](uint64_t v, const Entry& e) { return v < e.rva; });
    if (it == es.begin()) return info;
    --it;
    uint64_t dist = info.offset - it->rva;
    if (dist > kMaxSymbolDistance) return info;
    info.symbol = it->name;
    info.sym_offset = dist;
    info.from_map = true;
    return info;
}

std::string symbols_describe(uint64_t host_addr) {
    SymbolInfo s = symbols_lookup(host_addr);
    if (s.module == "?") return "0x" + hex64(host_addr);
    std::string out = s.module + "+0x" + hex64(s.offset);
    if (!s.symbol.empty()) {
        std::string name = s.symbol.size() > kMaxDescribeName ? s.symbol.substr(0, kMaxDescribeName) : s.symbol;
        out += " (" + name + "+0x" + hex64(s.sym_offset) + ")";
    }
    return out;
}

}  // namespace nxrt
