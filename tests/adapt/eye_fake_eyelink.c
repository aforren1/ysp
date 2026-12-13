/* The fake libeyelink_core as a shared library, for test_eye: the SDK's
 * function names, which ysp/eye.h's loader resolves as it would the real
 * library's. See eye_fake_eyelink.h. */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define FAKE_EL_EXPORT
#include "eye_fake_eyelink.h"
