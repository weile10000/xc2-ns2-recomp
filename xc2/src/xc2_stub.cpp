// SPDX-License-Identifier: GPL-3.0-or-later
// The exe half of the release split: xc2_rt.dll holds the runtime and the boot code, and this only hands the
// process to it. The player's build links this against the libraries lifted out of their own dump, so nothing
// lifted is in the DLL and nothing from the runtime is in the exe (upstream: fefw_stub.cpp / fefw_rt.dll).
//
// The module table lives here because the lifted symbols do: xc2_rt.dll must not reference any of them.
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "xc2_modules.h"

extern "C" int xc2_rt_main(int argc, char **argv);
// Both halves are compiled with the same XC2_BUILD_STAMP; the DLL returns its own so a mixed pair is caught here.
extern "C" const char* xc2_rt_build_stamp();

#ifndef XC2_BUILD_STAMP
#define XC2_BUILD_STAMP "unknown"
#endif

extern "C" {
extern const NxModule nxmod_main, nxmod_sdk, nxmod_subsdk0, nxmod_rtld;
extern const uint32_t nxmod_main_abi, nxmod_sdk_abi, nxmod_subsdk0_abi, nxmod_rtld_abi;
#ifdef XC2_MODULES_7
extern const NxModule nxmod_subsdk1, nxmod_subsdk2, nxmod_subsdk3;
extern const uint32_t nxmod_subsdk1_abi, nxmod_subsdk2_abi, nxmod_subsdk3_abi;
#endif
}

// The console loader's order: rtld first (it is the entry), then main, the subsdks, sdk.
#ifdef XC2_MODULES_7
static const ModEntry kModules[] = {
    {"rtld", &nxmod_rtld, &nxmod_rtld_abi},
    {"main", &nxmod_main, &nxmod_main_abi},
    {"subsdk0", &nxmod_subsdk0, &nxmod_subsdk0_abi},
    {"subsdk1", &nxmod_subsdk1, &nxmod_subsdk1_abi},
    {"subsdk2", &nxmod_subsdk2, &nxmod_subsdk2_abi},
    {"subsdk3", &nxmod_subsdk3, &nxmod_subsdk3_abi},
    {"sdk", &nxmod_sdk, &nxmod_sdk_abi},
};
#else
static const ModEntry kModules[] = {
    {"rtld", &nxmod_rtld, &nxmod_rtld_abi},
    {"main", &nxmod_main, &nxmod_main_abi},
    {"subsdk0", &nxmod_subsdk0, &nxmod_subsdk0_abi},
    {"sdk", &nxmod_sdk, &nxmod_sdk_abi},
};
#endif

// A mixed pair (an exe from one build beside a runtime DLL from another) used to crash inside the guest with a break
// and nothing to act on - issue #71 arrived exactly that way, a v0.2.7-10-g8105737-dirty exe next to a newer DLL. Say
// it here instead, where the message can name both stamps and the fix (run Set up so the exe is relinked).
static int check_build_pair() {
    const char* rt = xc2_rt_build_stamp();
    if (!rt || !*rt) return 0;                                        // an older DLL with no stamp to compare
    if (std::strcmp(XC2_BUILD_STAMP, "unknown") == 0) return 0;       // this exe was built without one
    if (std::strcmp(rt, XC2_BUILD_STAMP) == 0) return 0;
    std::fprintf(stderr,
                 "xc2_boot.exe is %s but xc2_rt.dll is %s: they come from different builds.\n"
                 "That pair crashes inside the game rather than here, so it is stopped now.\n"
                 "Run Set up again so xc2_boot.exe is relinked against this runtime, or reinstall the package.\n",
                 XC2_BUILD_STAMP, rt);
    return 3;
}

int main(int argc, char **argv) {
    if (const int rc = check_build_pair()) return rc;
    xc2_rt_set_modules(kModules, static_cast<int>(sizeof(kModules) / sizeof(kModules[0])));
    return xc2_rt_main(argc, argv);
}
