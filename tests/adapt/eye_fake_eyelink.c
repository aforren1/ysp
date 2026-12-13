/* The fake libeyelink_core as a shared library, for test_eye: the SDK's
 * function names, which ysp/eye.h's loader resolves as it would the real
 * library's. See eye_fake_eyelink.h. */
#define FAKE_EL_EXPORT
#include "eye_fake_eyelink.h"
