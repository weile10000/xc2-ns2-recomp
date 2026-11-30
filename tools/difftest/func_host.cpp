// SPDX-License-Identifier: GPL-3.0-or-later
// Host half of the FUNCTION-level differential test: runs real lifted functions from this game's own code and prints
// their final state, so func_diff.py can compare it with Unicorn running the same guest function.
//
//   func_host.exe <in.bin> <out.bin> <mem.bin>
//
// Input record (packed, little endian, 780 bytes): uint64 addr | uint64 x[31] | uint64 sp | uint8 v[32][16] | uint32 nzcv
// Output record (780 bytes): uint32 status | uint64 x[31] | uint64 sp | uint8 v[32][16] | uint32 nzcv | uint32 mem_crc
// status: 0 returned, 1 faulted (the caller treats "both sides faulted" as a skip), 2 no such function.
//
// A guest memory window is mapped at WIN_BASE and reloaded from mem.bin before every case, so one case's writes cannot
// leak into the next (which would turn one real difference into a cascade of fake ones). The window's CRC after the call
// is what the reference side compares, so a store to the wrong address shows up even when no register changes.
//
// The functions come from the lift output itself (func_diff.py extracts them verbatim from c_XXXX.cpp), so what runs
// here is the code that ships, not a re-lift.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <nxrecomp/cxx.h>

extern "C" {
extern const FnEntry funcs[];
extern const int func_count;
}

// The window and the register band are deliberately SMALL and CLOSE TOGETHER. A base register alone would fit any
// layout, but the game also uses scaled register offsets - [x1, x2, lsl #3] multiplies the index by 8 and lsl #4 by
// 16 - so the index must be small in absolute terms, not just inside the window. With every register in
// [WIN_BASE+0x1000, WIN_BASE+0x2000), base + 16*index + immediate still lands below WIN_BASE+0x40000, inside 512 KiB.
// The per-import sentinel page. The reference side maps it and stops on it (a guest PLT stub branches there); the host
// side never branches to it, but a function may read a GOT slot as DATA and dereference it - and then the two sides must
// see the same page, or one faults where the other reads zeros. That asymmetry cost a whole debugging round.
#define SENTINEL_IMPORT 0x20000000ULL
#define SENTINEL_IMPORT_SIZE 0x10000ULL

#define WIN_BASE 0x10000000ULL
#define WIN_SIZE 0x80000ULL           // 512 KiB
#define BAND_OFF 0x1000ULL            // registers live here ...
#define BAND_LEN 0x1000ULL            // ... within this span

// ---- runtime-provided symbols the lifted code calls (same set oracle/difftest/host.cpp stubs) ----------------------
// An import call ends the comparable prefix: the lifted side cannot run the service, and the reference side stops at
// the guest PLT stub's branch to a sentinel. So host_import does not return - it raises a private code that the case
// runner recognises, and the registers at that instant are what gets compared. RaiseException rather than longjmp:
// longjmp out of an __try block is undefined, and this call always happens inside one.
static const DWORD kImportStop = 0xE000C201u;
static uint64_t g_fault;      // where the lifted side faulted, for the skip diagnosis
static uint32_t g_import;     // the import the lifted side stopped at
static int g_disposition;     // 0 returned, 1 faulted, 2 stopped at an import

extern "C" {
void call_indirect(Ctx *c, uint64_t a) { (void)c; (void)a; }
void host_import(Ctx *c, uint32_t s) { (void)c; g_import = s; RaiseException(kImportStop, 0, 0, nullptr); }
void guest_trap(const char *what, uint64_t addr) { (void)what; (void)addr; }
void guest_unimpl(uint64_t pc, uint32_t insn, const char *what) { (void)pc; (void)insn; (void)what; }
void guest_svc(Ctx *c, uint32_t n) { (void)c; (void)n; }
uint64_t guest_mrs(Ctx *c, uint32_t r) { (void)c; (void)r; return 0; }
void guest_msr(Ctx *c, uint32_t r, uint64_t v) { (void)c; (void)r; (void)v; }
void stx_diag(Ctx *c, uint64_t a, uint64_t e, uint64_t s, uint64_t v, int b) { (void)c; (void)a; (void)e; (void)s; (void)v; (void)b; }
void nx_catch_call(Ctx *c, void (*body)(Ctx *, uint64_t)) { body(c, 0); }
}

#pragma pack(push, 1)
struct InRec { uint64_t addr; uint64_t x[31]; uint64_t sp; uint8_t v[32][16]; uint32_t nzcv; };
struct OutRec { uint32_t status; uint64_t x[31]; uint64_t sp; uint8_t v[32][16]; uint32_t nzcv; uint32_t mem_crc; uint64_t fault_addr; uint32_t import_id; };
#pragma pack(pop)

static uint32_t crc_table[256];
static void crc_init(void) {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crc_table[i] = c;
    }
}
static uint32_t crc32_of(const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

// GetExceptionInformation is only valid in the filter expression, so it has to be read there.
static int capture_fault(LPEXCEPTION_POINTERS ep) {
    if (ep && ep->ExceptionRecord && ep->ExceptionRecord->ExceptionCode == kImportStop) {
        g_disposition = 2;                       // the run stopped at an import: not a failure
        return EXCEPTION_EXECUTE_HANDLER;
    }
    g_disposition = 1;
    g_fault = (ep && ep->ExceptionRecord && ep->ExceptionRecord->NumberParameters > 1)
                  ? (uint64_t)ep->ExceptionRecord->ExceptionInformation[1] : 0;
    return EXCEPTION_EXECUTE_HANDLER;
}

static uint8_t *g_win;        // the mapped guest window
static uint8_t *g_pristine;   // its contents before each case
static uint8_t *g_img;        // the mapped module image (image bytes + .bss)
static uint8_t *g_img_pristine;
static size_t g_img_size;

static int run_one(const InRec *in, OutRec *out) {
    // Both sides must start every case from the same bytes. The reference side builds a fresh machine per case, so a
    // store into .bss from an earlier case cannot survive there; without this reset it survives on the lifted side,
    // and the next case reads a value only one side ever wrote. That is a harness artefact, not a lifter bug.
    memcpy(g_img, g_img_pristine, g_img_size);
    memcpy(g_win, g_pristine, (size_t)WIN_SIZE);
    Ctx c;
    memset(&c, 0, sizeof c);
    for (int i = 0; i < 31; i++) c.x[i] = in->x[i];
    c.x[31] = in->sp;
    memcpy(c.v, in->v, sizeof c.v);
    c.N = (in->nzcv >> 3) & 1;
    c.Z = (in->nzcv >> 2) & 1;
    c.C = (in->nzcv >> 1) & 1;
    c.V = in->nzcv & 1;
    c.ex_addr = ~0ull;
    void (*fn)(Ctx *) = nullptr;
    for (int i = 0; i < func_count; i++)
        if (funcs[i].addr == in->addr) { fn = funcs[i].fn; break; }
    if (!fn) return 2;
    g_fault = 0;
    g_import = 0xFFFFFFFFu;
    g_disposition = 0;
    __try {
        fn(&c);
    } __except (capture_fault(GetExceptionInformation())) {
    }
    if (g_disposition == 1) { out->import_id = 0xFFFFFFFFu; return 1; }
    out->import_id = g_disposition == 2 ? g_import : 0xFFFFFFFFu;
    for (int i = 0; i < 31; i++) out->x[i] = c.x[i];
    out->sp = c.x[31];
    memcpy(out->v, c.v, sizeof out->v);
    out->nzcv = ((uint32_t)c.N << 3) | ((uint32_t)c.Z << 2) | ((uint32_t)c.C << 1) | (uint32_t)c.V;
    out->mem_crc = crc32_of(g_win, (size_t)WIN_SIZE);
    out->fault_addr = 0;
    return 0;
}

int main(int argc, char **argv) {
    // argv: <in.bin> <out.bin> <mem.bin> <img.bin> <img_base hex> <img_size hex>
    if (argc < 7) { fprintf(stderr, "usage: func_host.exe <in.bin> <out.bin> <mem.bin> <img.bin> <base> <size>\n"); return 2; }
    crc_init();
    // The module image, mapped where the game maps it: a function may read its own rodata through adrp + a literal
    // load, and that address is not the window. Without this the lifted side faults where the reference does not.
    {
        const uint64_t ibase = _strtoui64(argv[5], nullptr, 16);
        const size_t isize = (size_t)_strtoui64(argv[6], nullptr, 16);
        void *im = VirtualAlloc((void *)(uintptr_t)ibase, isize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (im != (void *)(uintptr_t)ibase) { fprintf(stderr, "cannot map the image at %llx\n", (unsigned long long)ibase); return 2; }
        g_img = (uint8_t *)im;
        g_img_size = isize;
        g_img_pristine = (uint8_t *)malloc(isize);
        FILE *fi = fopen(argv[4], "rb");
        if (!fi) { fprintf(stderr, "cannot open %s\n", argv[4]); return 2; }
        fseek(fi, 0, SEEK_END);
        const long actual = ftell(fi);                 // the mapping is rounded up, the file is not
        fseek(fi, 0, SEEK_SET);
        if (actual <= 0 || (size_t)actual > isize || fread(im, 1, (size_t)actual, fi) != (size_t)actual) {
            fprintf(stderr, "short image read\n");
            return 2;
        }
        fclose(fi);
        memcpy(g_img_pristine, im, isize);
    }
    g_win = (uint8_t *)VirtualAlloc((void *)(uintptr_t)WIN_BASE, (size_t)WIN_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (g_win != (uint8_t *)(uintptr_t)WIN_BASE) { fprintf(stderr, "cannot map the guest window at %llx\n", (unsigned long long)WIN_BASE); return 2; }
    g_pristine = (uint8_t *)malloc((size_t)WIN_SIZE);
    if (VirtualAlloc((void *)(uintptr_t)SENTINEL_IMPORT, (size_t)SENTINEL_IMPORT_SIZE,
                     MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != (void *)(uintptr_t)SENTINEL_IMPORT) {
        fprintf(stderr, "cannot map the sentinel page\n");
        return 2;
    }
    FILE *m = fopen(argv[3], "rb");
    if (!m) { fprintf(stderr, "cannot open %s\n", argv[3]); return 2; }
    if (fread(g_pristine, 1, (size_t)WIN_SIZE, m) != (size_t)WIN_SIZE) { fprintf(stderr, "short mem read\n"); return 2; }
    fclose(m);

    FILE *f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size % (long)sizeof(InRec)) { fprintf(stderr, "bad input size %ld\n", size); return 2; }
    const int n = (int)(size / (long)sizeof(InRec));
    InRec *in = (InRec *)malloc((size_t)size);
    if (!in || fread(in, sizeof(InRec), (size_t)n, f) != (size_t)n) { fprintf(stderr, "short read\n"); return 2; }
    fclose(f);
    OutRec *out = (OutRec *)calloc((size_t)n, sizeof(OutRec));
    if (!out) return 2;
    for (int i = 0; i < n; i++) {
        out[i].status = (uint32_t)run_one(&in[i], &out[i]);
        if (out[i].status == 1) out[i].fault_addr = g_fault;
    }
    // run_one sets status 0 for both "returned" and "stopped at an import"; the import id tells them apart.
    FILE *g = fopen(argv[2], "wb");
    if (!g) { fprintf(stderr, "cannot write %s\n", argv[2]); return 2; }
    fwrite(out, sizeof(OutRec), (size_t)n, g);
    fclose(g);
    printf("%d cases\n", n);
    return 0;
}
