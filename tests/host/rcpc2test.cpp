// SPDX-License-Identifier: GPL-3.0-or-later

#include <asm/hwcap.h>
#include <signal.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../kernel/isa_compat.h"
#include "../../kernel/loader.h"
#include "../../kernel/signals.h"
#include "../../kernel/trap.h"
#include "../../kernel/vm.h"

static bool g_override_hwcap = false;
static unsigned long g_fake_hwcap = 0;

extern "C" unsigned long __real_getauxval(unsigned long type);
extern "C" unsigned long __wrap_getauxval(unsigned long type) {
  if (g_override_hwcap && type == AT_HWCAP) return g_fake_hwcap;
  return __real_getauxval(type);
}

namespace idroid {

uint32_t g_log_mask = 0;

void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
}

[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  abort();
}

namespace vm {
bool write_code(uint64_t, const void*, size_t, bool) { return false; }
}

namespace loader {
void patch_pacga(uint64_t, uint32_t) {}
bool is_pacga_branch(uint64_t, uint32_t) { return false; }
void corecrypto_trap(uint64_t) {}
}

namespace trap {
bool copy_in(void* dst, uint64_t src, size_t n) {
  return vm::range_in_guest(src, n) &&
         idroid_guest_write(dst, reinterpret_cast<const void*>(src), n) == 0;
}
}

}

using namespace idroid;

static int failures = 0;

static void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

static void fault_handler(int sig, siginfo_t*, void* ctx) {
  auto* uc = static_cast<ucontext_t*>(ctx);
  const uint64_t pc = uc->uc_mcontext.pc;
  if ((sig == SIGSEGV || sig == SIGBUS) &&
      pc >= reinterpret_cast<uint64_t>(idroid_guest_word_fault_lo) &&
      pc < reinterpret_cast<uint64_t>(idroid_guest_word_fault_hi)) {
    uc->uc_mcontext.pc = reinterpret_cast<uint64_t>(idroid_guest_word_recover);
    return;
  }
  signal(sig, SIG_DFL);
}

static uint8_t* map_guest_region(size_t len) {
  for (uint64_t addr = 0x200000000ull; addr + len < vm::guest_hi(); addr += 0x1000000ull) {
    void* p = mmap(reinterpret_cast<void*>(addr), len, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != MAP_FAILED) return static_cast<uint8_t*>(p);
  }
  fatal("could not map guest-range test pages");
}

static constexpr uint32_t enc_rcpc2(unsigned size_bits, unsigned opc, int imm9,
                                    unsigned rn, unsigned rt) {
  return (size_bits << 30) | (0x19u << 24) | (opc << 22) |
         ((static_cast<uint32_t>(imm9) & 0x1ffu) << 12) | ((rn & 31u) << 5) | (rt & 31u);
}

static bool run_insn(uint32_t* code_slot, ucontext_t& uc, uint32_t insn) {
  *code_slot = insn;
  uc.uc_mcontext.pc = reinterpret_cast<uint64_t>(code_slot);
  siginfo_t fault{};
  return isa_compat::emulate(&uc, &fault);
}

int main() {
  struct sigaction sa{};
  sa.sa_sigaction = fault_handler;
  sa.sa_flags = SA_SIGINFO | SA_NODEFER;
  sigemptyset(&sa.sa_mask);
  if (sigaction(SIGSEGV, &sa, nullptr) != 0 || sigaction(SIGBUS, &sa, nullptr) != 0)
    fatal("sigaction failed");

  const size_t kPage = vm::kPage;
  uint8_t* base = map_guest_region(4 * kPage);
  uint32_t* code = reinterpret_cast<uint32_t*>(base);
  uint8_t* rw = base + 0x1000;
  uint8_t* ro = base + 2 * kPage;
  uint8_t* none = base + 3 * kPage;

  const uint64_t ro_pattern = 0x1122334455667788ull;
  memcpy(ro, &ro_pattern, sizeof ro_pattern);
  if (mprotect(ro, kPage, PROT_READ) != 0) fatal("mprotect PROT_READ failed");
  if (mprotect(none, kPage, PROT_NONE) != 0) fatal("mprotect PROT_NONE failed");

  constexpr unsigned long kAllHwcap =
      HWCAP_JSCVT | HWCAP_PACA | HWCAP_PACG | HWCAP_LRCPC | HWCAP_ILRCPC | HWCAP_SHA3;

  g_override_hwcap = true;
  g_fake_hwcap = kAllHwcap;
  isa_compat::init();
  {
    ucontext_t uc{};
    uc.uc_mcontext.regs[0] = reinterpret_cast<uint64_t>(rw);
    uc.uc_mcontext.regs[19] = reinterpret_cast<uint64_t>(rw + 4);
    check(!run_insn(code, uc, 0xd901c27fu), "STLUR not emulated when HWCAP_ILRCPC is present");
    check(!run_insn(code, uc, 0xd9410008u), "LDAPUR not emulated when HWCAP_ILRCPC is present");
  }

  g_fake_hwcap = kAllHwcap & ~HWCAP_ILRCPC;
  isa_compat::init();

  {
    memset(rw, 0xaa, 64);
    ucontext_t uc{};
    uc.uc_mcontext.regs[19] = reinterpret_cast<uint64_t>(rw + 4);
    const uint64_t pc0 = reinterpret_cast<uint64_t>(code);
    bool ok = run_insn(code, uc, 0xd901c27fu);
    uint64_t written = 0xdeadbeefull;
    memcpy(&written, rw + 32, 8);
    check(ok && uc.uc_mcontext.pc == pc0 + 4 && written == 0 && rw[31] == 0xaa && rw[40] == 0xaa,
          "Firefox #3780 stlur xzr, [x19, #28] stores zero without clobbering neighbors");
  }

  {
    const uint64_t expect = 0xfedcba9876543210ull;
    memcpy(rw + 16, &expect, 8);
    ucontext_t uc{};
    uc.uc_mcontext.regs[0] = reinterpret_cast<uint64_t>(rw);
    uc.uc_mcontext.regs[8] = 0x1234ull;
    const uint64_t pc0 = reinterpret_cast<uint64_t>(code);
    bool ok = run_insn(code, uc, 0xd9410008u);
    check(ok && uc.uc_mcontext.pc == pc0 + 4 && uc.uc_mcontext.regs[8] == expect,
          "Rustudio #3780 ldapur x8, [x0, #16] loads 64-bit value");
  }

  {
    uint8_t* mid = rw + 512;
    memset(mid - 300, 0x55, 600);
    ucontext_t uc{};
    uc.uc_mcontext.regs[2] = reinterpret_cast<uint64_t>(mid);

    uc.uc_mcontext.regs[1] = 0xdeadbeef000000feull;
    check(run_insn(code, uc, enc_rcpc2(0, 0, -256, 2, 1)) && mid[-256] == 0xfe &&
              mid[-257] == 0x55 && mid[-255] == 0x55,
          "STLURB stores single byte at imm9=-256");

    mid[255] = 0xfe;
    uc.uc_mcontext.regs[3] = 0xffffffffffffffffull;
    check(run_insn(code, uc, enc_rcpc2(0, 1, 255, 2, 3)) && uc.uc_mcontext.regs[3] == 0xfeull,
          "LDAPURB zero-extends 0xfe at imm9=+255");

    mid[-1] = 0x80;
    check(run_insn(code, uc, enc_rcpc2(0, 2, -1, 2, 5)) &&
              uc.uc_mcontext.regs[5] == 0xffffffffffffff80ull,
          "LDAPURSB Xt sign-extends negative byte to 64 bits");
    mid[-1] = 0x7f;
    check(run_insn(code, uc, enc_rcpc2(0, 2, -1, 2, 5)) && uc.uc_mcontext.regs[5] == 0x7full,
          "LDAPURSB Xt keeps positive byte positive");

    mid[0] = 0x80;
    uc.uc_mcontext.regs[7] = 0xaaaaaaaaaaaaaaaaull;
    check(run_insn(code, uc, enc_rcpc2(0, 3, 0, 2, 7)) &&
              uc.uc_mcontext.regs[7] == 0x00000000ffffff80ull,
          "LDAPURSB Wt sign-extends to 32 bits and zeros upper 32 bits");

    uc.uc_mcontext.regs[9] = 0x1234567800008001ull;
    check(run_insn(code, uc, enc_rcpc2(1, 0, 12, 2, 9)), "STLURH stores 16-bit halfword");
    uc.uc_mcontext.regs[11] = 0xffffffffffffffffull;
    check(run_insn(code, uc, enc_rcpc2(1, 1, 12, 2, 11)) && uc.uc_mcontext.regs[11] == 0x8001ull,
          "LDAPURH zero-extends 16-bit halfword");

    check(run_insn(code, uc, enc_rcpc2(1, 2, 12, 2, 13)) &&
              uc.uc_mcontext.regs[13] == 0xffffffffffff8001ull,
          "LDAPURSH Xt sign-extends 16-bit halfword to 64 bits");
    uc.uc_mcontext.regs[15] = 0xbbbbbbbbbbbbbbbbull;
    check(run_insn(code, uc, enc_rcpc2(1, 3, 12, 2, 15)) &&
              uc.uc_mcontext.regs[15] == 0x00000000ffff8001ull,
          "LDAPURSH Wt sign-extends to 32 bits and zeros upper 32 bits");

    uc.uc_mcontext.regs[17] = 0x9999999980000001ull;
    check(run_insn(code, uc, enc_rcpc2(2, 0, -4, 2, 17)), "STLUR Wt stores 32-bit word");
    uc.uc_mcontext.regs[19] = 0xffffffffffffffffull;
    check(run_insn(code, uc, enc_rcpc2(2, 1, -4, 2, 19)) &&
              uc.uc_mcontext.regs[19] == 0x0000000080000001ull,
          "LDAPUR Wt zero-extends 32-bit word");
    check(run_insn(code, uc, enc_rcpc2(2, 2, -4, 2, 21)) &&
              uc.uc_mcontext.regs[21] == 0xffffffff80000001ull,
          "LDAPURSW Xt sign-extends 32-bit word to 64 bits");

    uc.uc_mcontext.regs[23] = 0x0123456789abcdefull;
    check(run_insn(code, uc, enc_rcpc2(3, 0, 24, 2, 23)), "STLUR Xt stores 64-bit doubleword");
    check(run_insn(code, uc, enc_rcpc2(3, 1, 24, 2, 24)) &&
              uc.uc_mcontext.regs[24] == 0x0123456789abcdefull,
          "LDAPUR Xt loads 64-bit doubleword");

    uc.uc_mcontext.sp = reinterpret_cast<uint64_t>(mid);
    const uint64_t saved_sp = uc.uc_mcontext.sp;
    const uint64_t pc0 = reinterpret_cast<uint64_t>(code);
    check(run_insn(code, uc, enc_rcpc2(3, 1, 24, 2, 31)) &&
              uc.uc_mcontext.pc == pc0 + 4 && uc.uc_mcontext.sp == saved_sp,
          "LDAPUR XZR discards result without touching SP");
  }

  {
    uint8_t* sp_base = rw + 1024;
    ucontext_t uc{};
    uc.uc_mcontext.sp = reinterpret_cast<uint64_t>(sp_base);
    uc.uc_mcontext.regs[1] = 0x0f1e2d3c4b5a6978ull;
    check(run_insn(code, uc, enc_rcpc2(3, 0, -16, 31, 1)), "STLUR with 16-byte aligned SP succeeds");
    check(run_insn(code, uc, enc_rcpc2(3, 1, -16, 31, 4)) &&
              uc.uc_mcontext.regs[4] == 0x0f1e2d3c4b5a6978ull,
          "LDAPUR with 16-byte aligned SP loads stored value");

    uc.uc_mcontext.sp = reinterpret_cast<uint64_t>(sp_base + 8);
    const uint64_t pc0 = reinterpret_cast<uint64_t>(code);
    check(!run_insn(code, uc, enc_rcpc2(3, 1, 0, 31, 4)) && uc.uc_mcontext.pc == pc0,
          "LDAPUR with misaligned SP fails CheckSPAlignment");
  }

  {
    uint8_t* u = rw + 1200;
    memset(u, 0, 32);
    ucontext_t uc{};
    uc.uc_mcontext.regs[0] = reinterpret_cast<uint64_t>(u);
    uc.uc_mcontext.regs[1] = 0xabcdull;
    check(run_insn(code, uc, enc_rcpc2(1, 0, 1, 0, 1)) &&
              run_insn(code, uc, enc_rcpc2(1, 1, 1, 0, 2)) && uc.uc_mcontext.regs[2] == 0xabcdull,
          "unaligned 16-bit STLURH/LDAPURH round-trips");

    uc.uc_mcontext.regs[1] = 0x89abcdefull;
    check(run_insn(code, uc, enc_rcpc2(2, 0, 3, 0, 1)) &&
              run_insn(code, uc, enc_rcpc2(2, 1, 3, 0, 2)) &&
              uc.uc_mcontext.regs[2] == 0x89abcdefull,
          "unaligned 32-bit STLUR/LDAPUR round-trips");

    uc.uc_mcontext.regs[1] = 0x1122334455667788ull;
    check(run_insn(code, uc, enc_rcpc2(3, 0, 5, 0, 1)) &&
              run_insn(code, uc, enc_rcpc2(3, 1, 5, 0, 2)) &&
              uc.uc_mcontext.regs[2] == 0x1122334455667788ull,
          "unaligned 64-bit STLUR/LDAPUR round-trips");

    uint8_t* boundary = base + kPage;
    uc.uc_mcontext.regs[0] = reinterpret_cast<uint64_t>(boundary);
    uc.uc_mcontext.regs[1] = 0xa1b2c3d4e5f60718ull;
    check(run_insn(code, uc, enc_rcpc2(3, 0, -3, 0, 1)) &&
              run_insn(code, uc, enc_rcpc2(3, 1, -3, 0, 2)) &&
              uc.uc_mcontext.regs[2] == 0xa1b2c3d4e5f60718ull,
          "cross-page unaligned 64-bit STLUR/LDAPUR round-trips");
  }

  {
    ucontext_t uc{};
    const uint64_t pc0 = reinterpret_cast<uint64_t>(code);

    uc.uc_mcontext.regs[0] = reinterpret_cast<uint64_t>(ro);
    uc.uc_mcontext.regs[1] = 0xdeadbeefull;
    check(run_insn(code, uc, enc_rcpc2(3, 1, 0, 0, 2)) && uc.uc_mcontext.regs[2] == ro_pattern,
          "LDAPUR reads PROT_READ guest page");
    check(!run_insn(code, uc, enc_rcpc2(3, 0, 0, 0, 1)) && uc.uc_mcontext.pc == pc0,
          "STLUR to PROT_READ guest page fails cleanly via fault recovery");
    uint64_t ro_after = 0;
    memcpy(&ro_after, ro, 8);
    check(ro_after == ro_pattern, "PROT_READ page untouched after failed STLUR");

    uc.uc_mcontext.regs[0] = reinterpret_cast<uint64_t>(none);
    uc.uc_mcontext.regs[2] = 0x7777ull;
    check(!run_insn(code, uc, enc_rcpc2(3, 1, 0, 0, 2)) &&
              uc.uc_mcontext.pc == pc0 && uc.uc_mcontext.regs[2] == 0x7777ull,
          "LDAPUR from PROT_NONE guest page fails cleanly without clobbering Rt");
    check(!run_insn(code, uc, enc_rcpc2(3, 0, 0, 0, 1)) && uc.uc_mcontext.pc == pc0,
          "STLUR to PROT_NONE guest page fails cleanly");

    uc.uc_mcontext.regs[0] = reinterpret_cast<uint64_t>(ro);
    check(!run_insn(code, uc, enc_rcpc2(3, 0, -2, 0, 1)) && uc.uc_mcontext.pc == pc0,
          "cross-page STLUR into PROT_READ fails cleanly");
    uc.uc_mcontext.regs[0] = reinterpret_cast<uint64_t>(none);
    check(!run_insn(code, uc, enc_rcpc2(3, 1, -2, 0, 2)) && uc.uc_mcontext.pc == pc0,
          "cross-page LDAPUR into PROT_NONE fails cleanly");

    uc.uc_mcontext.regs[0] = 0;
    check(!run_insn(code, uc, enc_rcpc2(3, 1, 16, 0, 2)) && uc.uc_mcontext.pc == pc0,
          "LDAPUR outside guest range returns false");
    check(!run_insn(code, uc, enc_rcpc2(3, 0, 16, 0, 1)) && uc.uc_mcontext.pc == pc0,
          "STLUR outside guest range returns false");
  }

  {
    ucontext_t uc{};
    uc.uc_mcontext.regs[0] = reinterpret_cast<uint64_t>(rw);
    const uint64_t pc0 = reinterpret_cast<uint64_t>(code);
    check(!run_insn(code, uc, 0x99c00000u) && uc.uc_mcontext.pc == pc0,
          "unallocated size=10 opc=11 rejected");
    check(!run_insn(code, uc, 0xd9800000u) && uc.uc_mcontext.pc == pc0,
          "unallocated size=11 opc=10 rejected");
    check(!run_insn(code, uc, 0xd9c00000u) && uc.uc_mcontext.pc == pc0,
          "unallocated size=11 opc=11 rejected");
    check(!run_insn(code, uc, 0xd9200000u) && uc.uc_mcontext.pc == pc0,
          "non-RCpc2 bit21=1 rejected");
    check(!run_insn(code, uc, 0xd9000400u) && uc.uc_mcontext.pc == pc0,
          "non-RCpc2 bits[11:10]!=0 rejected");

    uc.uc_mcontext.pc = reinterpret_cast<uint64_t>(none);
    siginfo_t fault{};
    check(!isa_compat::emulate(&uc, &fault) && uc.uc_mcontext.pc == reinterpret_cast<uint64_t>(none),
          "emulate with PROT_NONE pc returns false cleanly");
  }

  munmap(base, 4 * kPage);
  if (failures) {
    fprintf(stderr, "rcpc2test: %d failure(s)\n", failures);
    return 1;
  }
  printf("rcpc2test: all passed\n");
  return 0;
}
