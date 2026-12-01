// SPDX-License-Identifier: GPL-3.0-or-later
// Host-code symbolisation from the MSVC-format linker maps (link.exe /MAP) that sit next to the binaries.
//   Address         Publics by Value              Rva+Base               Lib:Object
//   0001:00000010       ?name@@YAXXZ              0000000140001010 f   file.obj
// Used by the crash handler and the watchdog to name host frames without a PDB.
#pragma once
#include <cstdint>
#include <string>

namespace nxrt {

struct SymbolInfo {
    std::string module;   // "nxrt_tests.exe" (file name only), or "?" when the address is in no loaded module
    uint64_t offset = 0;  // address - module base
    std::string symbol;   // nearest preceding public symbol (undecorated when possible), empty when unknown
    uint64_t sym_offset = 0;  // address - symbol start
    bool from_map = false;
};

// Loads every map that describes this process: the main exe's, the sidecar guest names, and the map of the module this
// code is in when that is not the exe (the release split's xc2_rt.dll - see symbols_load_image_map below).
// Without an argument it looks next to the running exe (same name, .map extension); when that is not there, in the folder
// the exe's PDB was written to (the build folder: an exe copied to a play folder without its map). Either way the map's
// "Timestamp is" line must equal that module's header time stamp, i.e. the map belongs to this build: a map left over
// from an older link names the wrong function. Returns the total number of symbols loaded (0 = no map found anywhere).
// With an explicit path it loads exactly that file and nothing else (tests, and a caller that knows its map).
size_t symbols_load_map(const char* map_path = nullptr);
std::string symbols_map_path();   // the file the last symbols_load_map read ("" when none)
// Same, from text (tests): the base the Rva+Base column was written for comes from the map's own "Preferred load address".
size_t symbols_load_map_text(const std::string& text);
size_t symbols_count();

// Maps of modules other than the main exe. The release build puts the runtime in xc2_rt.dll, whose CMake link writes
// xc2_rt.map beside it, while Zig gives the exe no map at all (HANDOVER 541) - so the DLL's map is the only table that can
// name the runtime frames a freeze dump is full of. Registering a map for a module makes symbols_lookup resolve frames
// inside it, so a dump reads "xc2_rt.dll+0x1a2b (nxrt::gfx::Device::create+0x3c)" instead of an offset.
//
// A map beside a module is used only when its "Timestamp is" line equals that module's header time stamp; a stale map is
// refused and the frames stay module+offset (measured 2026-12-01: build\release\xc2_rt.map was five days older than the
// DLL next to it). Returns the number of symbols; 0 unloads the module's table.
size_t symbols_load_image_map(void* module, const char* map_path = nullptr);  // nullptr path: <module>.map
// Same, from text and without the timestamp check: a fabricated map in a test has no build to match.
size_t symbols_load_image_map_text(void* module, const std::string& text);
size_t symbols_image_count();   // modules with a table loaded (the main exe's own map is not counted)
// One entry per map for the start-up log, main exe first:
// "xc2_boot.exe: 75232 symbols from C:\...\xc2_boot.map; xc2_rt.dll: 81234 symbols from C:\...\xc2_rt.map".
std::string symbols_maps_report();
// What symbols_describe says about a function of this very module. The start-up log prints it, so a map that was found
// but does not resolve (wrong build, wrong module) is visible in every log instead of only in the dump that needed it.
std::string symbols_self_check();
// Resolve a host code address. Never throws, never allocates beyond the returned strings, safe to call from the crash handler
// only when symbols_load_map has run earlier (the lookup itself allocates strings: the crash handler tolerates that).
SymbolInfo symbols_lookup(uint64_t host_addr);
// "module+0xOFFSET (symbol+0xN)" or "module+0xOFFSET" or "0xADDR".
std::string symbols_describe(uint64_t host_addr);

// Guest names for the lifted functions. The linker map names each one "f_<guest VA>" (an address, in hex); the
// sidecar that tools/build/guest-symbols.ps1 writes - one "0x<guest VA> TAB <module> TAB <name>" line per exported
// symbol, ascending - gives the same address the name the lift had, so a thread dump reads
// "subsdk0!movie::MediaDecoder::Stop+0x12". symbols_load_map reads <exe>.names next to the map; a build without it
// keeps the f_ names and nothing else changes.
size_t symbols_load_guest_names(const char* names_path = nullptr);  // empty argument: <map path>.names
size_t symbols_load_guest_names_text(const std::string& text);      // same, for tests
size_t symbols_guest_count();
// The name of a lifted function, by its start address: "module!name" when the sidecar names that exact address,
// otherwise the map's own "f_<VA>". Never empty, never throws.
std::string symbols_describe_guest(uint64_t guest_addr);

}  // namespace nxrt
