/* SPDX-License-Identifier: MIT
 * The check build's assert(): it says what does not hold and goes on. No include guard, as with the original. */
#undef assert
#ifdef __cplusplus
extern "C" {
#endif
void sweet_assert_failed(const char *func, const char *file, int line, const char *what);
#ifdef __cplusplus
}
#endif
#define assert(e) (__builtin_expect(!(e), 0) ? sweet_assert_failed(__func__, __FILE__, __LINE__, #e) : (void)0)
#ifndef __cplusplus
#undef static_assert
#define static_assert _Static_assert
#endif
