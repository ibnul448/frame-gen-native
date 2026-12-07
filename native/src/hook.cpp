// PLT/GOT hook: ganti pointer eglSwapBuffers (dll) di semua library game (aarch64).
#include <link.h>
#include <elf.h>
#include <sys/mman.h>
#include <unistd.h>
#include <string.h>
#include <dlfcn.h>
#include <stdint.h>
#include <thread>
#include <android/log.h>
#include "common.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "FrameGenNative", __VA_ARGS__)

#ifndef R_AARCH64_ABS64
#define R_AARCH64_ABS64 257
#endif
#ifndef R_AARCH64_GLOB_DAT
#define R_AARCH64_GLOB_DAT 1025
#endif
#ifndef R_AARCH64_JUMP_SLOT
#define R_AARCH64_JUMP_SLOT 1026
#endif
#define FG_R_SYM(i) ((i) >> 32)
#define FG_R_TYPE(i) ((i) & 0xffffffffu)

struct Target { const char* name; void* repl; };
struct Ctx { Target* t; int n; int patched; uintptr_t self; };

static void patch_slot(void** slot, void* repl) {
    long ps = sysconf(_SC_PAGESIZE);
    uintptr_t page = (uintptr_t)slot & ~(uintptr_t)(ps - 1);
    mprotect((void*)page, (size_t)ps, PROT_READ | PROT_WRITE);
    *slot = repl;
}

static void scan_relocs(const ElfW(Rela)* r, size_t count, const ElfW(Sym)* symtab, const char* strtab,
                        uintptr_t base, Ctx* c) {
    for (size_t i = 0; i < count; i++) {
        uint32_t type = (uint32_t)FG_R_TYPE(r[i].r_info);
        if (type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT && type != R_AARCH64_ABS64) continue;
        uint32_t si = (uint32_t)FG_R_SYM(r[i].r_info);
        if (si == 0) continue;
        const char* nm = strtab + symtab[si].st_name;
        for (int k = 0; k < c->n; k++) {
            if (strcmp(nm, c->t[k].name) == 0) {
                void** slot = (void**)(base + r[i].r_offset);
                if (*slot != c->t[k].repl) {
                    patch_slot(slot, c->t[k].repl);
                    c->patched++;
                }
            }
        }
    }
}

static int phdr_cb(struct dl_phdr_info* info, size_t, void* data) {
    Ctx* c = (Ctx*)data;
    uintptr_t base = (uintptr_t)info->dlpi_addr;
    if (base == c->self) return 0;
    const char* nm = info->dlpi_name ? info->dlpi_name : "";
    if (strstr(nm, "libEGL.so") || strstr(nm, "libGLES") || strstr(nm, "libc.so") ||
        strstr(nm, "libdl.so") || strstr(nm, "libm.so") || strstr(nm, "linker")) return 0;

    const ElfW(Dyn)* dyn = nullptr;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) {
            dyn = (const ElfW(Dyn)*)(base + info->dlpi_phdr[i].p_vaddr);
            break;
        }
    }
    if (!dyn) return 0;
    auto fix = [&](uintptr_t p) -> uintptr_t { return p < base ? p + base : p; };

    const ElfW(Sym)* symtab = nullptr;
    const char* strtab = nullptr;
    const ElfW(Rela)* jmprel = nullptr;
    const ElfW(Rela)* rela = nullptr;
    size_t pltsz = 0, relasz = 0;
    for (const ElfW(Dyn)* d = dyn; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
            case DT_SYMTAB: symtab = (const ElfW(Sym)*)fix(d->d_un.d_ptr); break;
            case DT_STRTAB: strtab = (const char*)fix(d->d_un.d_ptr); break;
            case DT_JMPREL: jmprel = (const ElfW(Rela)*)fix(d->d_un.d_ptr); break;
            case DT_PLTRELSZ: pltsz = d->d_un.d_val; break;
            case DT_RELA: rela = (const ElfW(Rela)*)fix(d->d_un.d_ptr); break;
            case DT_RELASZ: relasz = d->d_un.d_val; break;
            default: break;
        }
    }
    if (!symtab || !strtab) return 0;
    if (jmprel && pltsz) scan_relocs(jmprel, pltsz / sizeof(ElfW(Rela)), symtab, strtab, base, c);
    if (rela && relasz) scan_relocs(rela, relasz / sizeof(ElfW(Rela)), symtab, strtab, base, c);
    return 0;
}

static void hook_loop() {
    Dl_info di;
    uintptr_t self = 0;
    if (dladdr((void*)&hook_loop, &di)) self = (uintptr_t)di.dli_fbase;

    Target t[3] = {
        {"eglSwapBuffers", (void*)&fg_eglSwapBuffers},
        {"eglSwapBuffersWithDamageKHR", (void*)&fg_eglSwapBuffersWithDamage},
        {"eglGetProcAddress", (void*)&fg_eglGetProcAddress},
    };
    for (int i = 0;; i++) {
        Ctx c{t, 3, 0, self};
        dl_iterate_phdr(phdr_cb, &c);
        if (c.patched) LOGI("GOT dipatch: %d slot (iterasi %d)", c.patched, i);
        usleep(i < 120 ? 500000 : 5000000);   // 1 menit pertama rapat (library game dimuat belakangan)
    }
}

void fg_start_hooking() {
    std::thread(hook_loop).detach();
}
