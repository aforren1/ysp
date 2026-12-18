/* The fake libeyelink_core as a shared library, for test_eye: the SDK's
 * function names, which ysp/eye.h's loader resolves as it would the real
 * library's. See eye_fake_eyelink.h.
 *
 * A program that cannot reach the state (examples/eye/check.c in CI, by
 * YSP_EYELINK_PATH or --lib) gets the tests' defaults at load: 1000 Hz,
 * both eyes, the tracker's clock offset and reply times; without them the
 * fake runs at 0 Hz with one eye. test_eye resets the state after it
 * loads the library, so it sees the same state as before. */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define FAKE_EL_EXPORT
#define FAKE_EL_LOAD_DEFAULTS
#include "eye_fake_eyelink.h"

#if defined(_WIN32)
BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID reserved);
BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID reserved) {
    (void)inst;
    (void)reserved;
    if (why == DLL_PROCESS_ATTACH) fake_el_reset();
    return TRUE;
}
#else
__attribute__((constructor)) static void fake_el__load(void) { fake_el_reset(); }
#endif
