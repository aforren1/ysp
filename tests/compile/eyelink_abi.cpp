/* Compile check: ysp/eye.h's declarations of libeyelink_core's functions and
 * of its sample and event structs against the EyeLink Developers Kit's own
 * eyelink.h, core_expt.h and eye_data.h. Built only when CMake finds those headers
 * (YSP_EYELINK_INCLUDE_DIR). Each function's type in yeye_eyelink_fns must
 * equal eyelink.h's after one allowed substitution: any pointer is void*
 * (the table takes ALL_DATA* as void* and keeps no SDK type). decltype does
 * not evaluate its operand, so nothing is linked; running it only returns
 * 0. */
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#include <core_expt.h>   /* eyelink.h, eye_data.h, and the connection calls */

#include <cstddef>
#include <type_traits>

template <class T> struct yeye_norm { typedef T type; };
template <class T> struct yeye_norm<T*> { typedef void* type; };
template <class T> struct yeye_norm<T* const> { typedef void* type; };

template <class F> struct yeye_sig;
template <class R, class... A> struct yeye_sig<R (YEYE_ELCALL*)(A...)> {
    typedef typename yeye_norm<R>::type (*type)(typename yeye_norm<A>::type...);
};

#define YEYE_ABI(f)                                                                                  \
    static_assert(std::is_same<yeye_sig<decltype(&::f)>::type,                                      \
                               yeye_sig<decltype(yeye_eyelink_fns::f)>::type>::value,                \
                  "ysp/eye.h declares " #f " unlike eyelink.h")

YEYE_ABI(open_eyelink_connection);
YEYE_ABI(close_eyelink_connection);
YEYE_ABI(set_eyelink_address);
YEYE_ABI(eyelink_is_connected);
YEYE_ABI(eyelink_get_tracker_version);
YEYE_ABI(eyelink_dll_version);
YEYE_ABI(eyelink_eye_available);
YEYE_ABI(eyelink_mode_data);
YEYE_ABI(eyelink_get_next_data);
YEYE_ABI(eyelink_get_float_data);
YEYE_ABI(eyelink_request_time);
YEYE_ABI(eyelink_read_time);
YEYE_ABI(eyelink_tracker_double_usec);
YEYE_ABI(eyelink_reset_data);
YEYE_ABI(eyelink_data_start);
YEYE_ABI(eyelink_data_stop);
YEYE_ABI(eyelink_current_mode);
YEYE_ABI(eyelink_abort);
YEYE_ABI(eyelink_send_command);
YEYE_ABI(eyelink_command_result);
YEYE_ABI(eyelink_last_message);
YEYE_ABI(eyelink_send_message_ex);
YEYE_ABI(open_data_file);
YEYE_ABI(close_data_file);
YEYE_ABI(receive_data_file);
YEYE_ABI(eyelink_start_setup);
YEYE_ABI(eyelink_target_check);
YEYE_ABI(eyelink_accept_trigger);
YEYE_ABI(eyelink_cal_result);
YEYE_ABI(eyelink_cal_message);
YEYE_ABI(eyelink_send_keybutton);
YEYE_ABI(eyelink_driftcorr_start);
YEYE_ABI(eyelink_apply_driftcorr);
YEYE_ABI(eyelink_read_request);
YEYE_ABI(eyelink_read_reply);

/* The structs the backend reads, field by field. */
#define YEYE_OFF(mine, theirs, f)                                                                    \
    static_assert(offsetof(mine, f) == offsetof(theirs, f), #theirs "." #f " moved")
YEYE_OFF(yeye__el_fsample, FSAMPLE, time);
YEYE_OFF(yeye__el_fsample, FSAMPLE, type);
YEYE_OFF(yeye__el_fsample, FSAMPLE, flags);
YEYE_OFF(yeye__el_fsample, FSAMPLE, pa);
YEYE_OFF(yeye__el_fsample, FSAMPLE, gx);
YEYE_OFF(yeye__el_fsample, FSAMPLE, gy);
YEYE_OFF(yeye__el_fsample, FSAMPLE, rx);
YEYE_OFF(yeye__el_fsample, FSAMPLE, ry);
YEYE_OFF(yeye__el_fsample, FSAMPLE, hdata);
static_assert(sizeof(yeye__el_fsample) == sizeof(FSAMPLE), "FSAMPLE's size");
YEYE_OFF(yeye__el_fevent, FEVENT, time);
YEYE_OFF(yeye__el_fevent, FEVENT, type);
YEYE_OFF(yeye__el_fevent, FEVENT, eye);
YEYE_OFF(yeye__el_fevent, FEVENT, sttime);
YEYE_OFF(yeye__el_fevent, FEVENT, entime);
YEYE_OFF(yeye__el_fevent, FEVENT, gstx);
YEYE_OFF(yeye__el_fevent, FEVENT, gsty);
YEYE_OFF(yeye__el_fevent, FEVENT, sta);
YEYE_OFF(yeye__el_fevent, FEVENT, genx);
YEYE_OFF(yeye__el_fevent, FEVENT, geny);
YEYE_OFF(yeye__el_fevent, FEVENT, gavx);
YEYE_OFF(yeye__el_fevent, FEVENT, gavy);
YEYE_OFF(yeye__el_fevent, FEVENT, ava);
YEYE_OFF(yeye__el_fevent, FEVENT, pvel);
YEYE_OFF(yeye__el_fevent, FEVENT, status);
static_assert(sizeof(ALLF_DATA) <= 512, "the backend's buffer holds ALLF_DATA");

/* The constants the backend spells out. */
static_assert(SAMPLE_TYPE == YEYE__EL_SAMPLE_TYPE, "SAMPLE_TYPE");
static_assert(STARTBLINK == YEYE__EL_STARTBLINK && ENDFIX == YEYE__EL_ENDFIX, "event codes");
static_assert(STARTSACC == YEYE__EL_STARTSACC && ENDSACC == YEYE__EL_ENDSACC, "event codes");
static_assert(LOST_DATA_EVENT == YEYE__EL_LOST_DATA, "LOST_DATA_EVENT");
static_assert(SAMPLE_LEFT == YEYE__EL_SAMPLE_LEFT && SAMPLE_RIGHT == YEYE__EL_SAMPLE_RIGHT, "SAMPLE_LEFT, _RIGHT");
static_assert(SAMPLE_ADD_OFFSET == YEYE__EL_ADD_OFFSET, "SAMPLE_ADD_OFFSET");
static_assert(MISSING_DATA == -32768, "MISSING_DATA");
static_assert(NO_REPLY == YEYE__EL_NO_REPLY && OK_RESULT == YEYE__EL_OK_RESULT, "results");
static_assert(ABORT_RESULT == YEYE__EL_ABORT_RESULT, "ABORT_RESULT");
static_assert(WRONG_LINK_VERSION == YEYE__EL_WRONG_LINK, "WRONG_LINK_VERSION");
static_assert(IN_SETUP_MODE == YEYE__EL_IN_SETUP && IN_RECORD_MODE == YEYE__EL_IN_RECORD, "modes");
static_assert(IN_TARGET_MODE == YEYE__EL_IN_TARGET, "IN_TARGET_MODE");
static_assert(IN_IDLE_MODE == YEYE_EL_MODE_IDLE && IN_SETUP_MODE == YEYE_EL_MODE_SETUP &&
              IN_RECORD_MODE == YEYE_EL_MODE_RECORD && IN_TARGET_MODE == YEYE_EL_MODE_TARGET &&
              IN_DRIFTCORR_MODE == YEYE_EL_MODE_DRIFTCORR && IN_IMAGE_MODE == YEYE_EL_MODE_IMAGE &&
              IN_USER_MENU == YEYE_EL_MODE_USER_MENU && IN_PLAYBACK_MODE == YEYE_EL_MODE_PLAYBACK &&
              IN_DISCONNECT_MODE == YEYE_EL_MODE_DISCONNECT, "YEYE_EL_MODE_*");
static_assert(KB_PRESS == YEYE__EL_KB_PRESS, "KB_PRESS");
static_assert((RECORD_FILE_SAMPLES | RECORD_FILE_EVENTS | RECORD_LINK_SAMPLES | RECORD_LINK_EVENTS) ==
              YEYE__EL_RECORD_ALL, "RECORD_* flags");

int main() { return 0; }
