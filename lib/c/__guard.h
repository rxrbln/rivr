/* rivr C++: local statics that one thread makes while others wait ([stmt.dcl]/3), for programs without a C++ library
 * Copyright (C) 2026 René Rebe <rene@exactco.de>
 * SPDX-License-Identifier: GPL-2.0-only
 */
extern "C" {
#ifdef _WIN32
__declspec(dllimport) void __stdcall Sleep(unsigned long);
#define __rivr_wait() Sleep(1)
#else
#define __rivr_str(x) #x
#define __rivr_name(prefix, x) __rivr_str(prefix) x
int __rivr_usleep(unsigned) __asm__(__rivr_name(__USER_LABEL_PREFIX__, "usleep"));
#undef __rivr_name
#undef __rivr_str
#define __rivr_wait() __rivr_usleep(500)
#endif
/* byte 0: the object is there, byte 1: a thread makes it */
inline int __rivr_guard_acquire(unsigned char* g) noexcept {
  for (; __atomic_test_and_set(g + 1, __ATOMIC_ACQUIRE); __rivr_wait())
    if (__atomic_load_n(g, __ATOMIC_ACQUIRE))
      return 0;
  if (!*g)
    return 1;
  __atomic_clear(g + 1, __ATOMIC_RELEASE);
  return 0;
}
inline void __rivr_guard_abort(unsigned char* g) noexcept { __atomic_clear(g + 1, __ATOMIC_RELEASE); }
inline void __rivr_guard_release(unsigned char* g) noexcept {
  __atomic_store_n(g, 1, __ATOMIC_RELEASE);
  __atomic_clear(g + 1, __ATOMIC_RELEASE);
}
}
#undef __rivr_wait
