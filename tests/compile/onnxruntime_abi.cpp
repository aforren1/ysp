/* Compile check: ysp/eye.h's slots in ONNX Runtime's OrtApi table and its
 * function types against the vendored onnxruntime_c_api.h
 * (tools/vendor_eye_cam.py --write). Built only when CMake finds that
 * header. Each slot's index must be the member's offset in OrtApi, and the
 * type eye.h calls it through must equal the header's after two allowed
 * substitutions: any pointer is void*, any enum is int. decltype does not
 * evaluate its operand, so nothing is linked; running it only returns 0. */
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#include <onnxruntime_c_api.h>

#include <cstddef>
#include <type_traits>

/* the header marks its members warn_unused_result, which a template
 * argument drops */
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wignored-attributes"
#endif

template <class T, bool E = std::is_enum<T>::value> struct yeye_norm { typedef T type; };
template <class T> struct yeye_norm<T, true> { typedef int type; };
template <class T> struct yeye_norm<T*, false> { typedef void* type; };
template <class T> struct yeye_norm<T* const, false> { typedef void* type; };

template <class F> struct yeye_sig;
template <class R, class... A> struct yeye_sig<R (ORT_API_CALL*)(A...)> {
    typedef typename yeye_norm<R>::type (*type)(typename yeye_norm<A>::type...);
};
#if __cplusplus >= 201703L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201703L)
template <class R, class... A> struct yeye_sig<R (ORT_API_CALL*)(A...) noexcept> {
    typedef typename yeye_norm<R>::type (*type)(typename yeye_norm<A>::type...);
};
#endif

#define YEYE_ORT_ABI(member, slot, T)                                                                   \
    static_assert(offsetof(OrtApi, member) == YEYE__ORT_##slot * sizeof(void*),                          \
                  "ysp/eye.h's slot for " #member " is not its index in OrtApi");                         \
    static_assert(std::is_same<yeye_sig<decltype(OrtApi::member)>::type, yeye_sig<T>::type>::value,       \
                  "ysp/eye.h calls " #member " unlike onnxruntime_c_api.h")

YEYE_ORT_ABI(GetErrorMessage, GET_ERROR_MESSAGE, yeye__ort_errmsg_t);
YEYE_ORT_ABI(CreateEnv, CREATE_ENV, yeye__ort_create_env_t);
YEYE_ORT_ABI(CreateSessionFromArray, CREATE_SESSION_FROM_ARRAY, yeye__ort_session_array_t);
YEYE_ORT_ABI(Run, RUN, yeye__ort_run_t);
YEYE_ORT_ABI(CreateSessionOptions, CREATE_SESSION_OPTIONS, yeye__ort_out_t);
YEYE_ORT_ABI(SetSessionExecutionMode, SET_SESSION_EXECUTION_MODE, yeye__ort_opt_int_t);
YEYE_ORT_ABI(SetSessionLogSeverityLevel, SET_SESSION_LOG_SEVERITY_LEVEL, yeye__ort_opt_int_t);
YEYE_ORT_ABI(SetSessionGraphOptimizationLevel, SET_SESSION_GRAPH_OPTIMIZATION_LEVEL, yeye__ort_opt_int_t);
YEYE_ORT_ABI(SetIntraOpNumThreads, SET_INTRA_OP_NUM_THREADS, yeye__ort_opt_int_t);
YEYE_ORT_ABI(SetInterOpNumThreads, SET_INTER_OP_NUM_THREADS, yeye__ort_opt_int_t);
YEYE_ORT_ABI(SessionGetInputCount, SESSION_GET_INPUT_COUNT, yeye__ort_count_t);
YEYE_ORT_ABI(SessionGetOutputCount, SESSION_GET_OUTPUT_COUNT, yeye__ort_count_t);
YEYE_ORT_ABI(CreateTensorWithDataAsOrtValue, CREATE_TENSOR_WITH_DATA_AS_ORT_VALUE, yeye__ort_tensor_t);
YEYE_ORT_ABI(CreateCpuMemoryInfo, CREATE_CPU_MEMORY_INFO, yeye__ort_meminfo_t);
YEYE_ORT_ABI(ReleaseEnv, RELEASE_ENV, yeye__ort_release_t);
YEYE_ORT_ABI(ReleaseStatus, RELEASE_STATUS, yeye__ort_release_t);
YEYE_ORT_ABI(ReleaseMemoryInfo, RELEASE_MEMORY_INFO, yeye__ort_release_t);
YEYE_ORT_ABI(ReleaseSession, RELEASE_SESSION, yeye__ort_release_t);
YEYE_ORT_ABI(ReleaseValue, RELEASE_VALUE, yeye__ort_release_t);
YEYE_ORT_ABI(ReleaseSessionOptions, RELEASE_SESSION_OPTIONS, yeye__ort_release_t);
YEYE_ORT_ABI(AddSessionConfigEntry, ADD_SESSION_CONFIG_ENTRY, yeye__ort_config_t);

/* the table is copied up to the last slot used */
static_assert(sizeof(OrtApi) >= YEYE__ORT_NFN * sizeof(void*), "OrtApi is shorter than the slots eye.h copies");
static_assert(YEYE__ORT_API_VERSION <= ORT_API_VERSION, "eye.h asks for a newer API than the header's");
static_assert(offsetof(OrtApiBase, GetApi) == offsetof(yeye__ort_base, get_api) &&
                  offsetof(OrtApiBase, GetVersionString) == offsetof(yeye__ort_base, get_version),
              "ysp/eye.h's OrtApiBase is laid out unlike onnxruntime_c_api.h's");
static_assert(ORT_LOGGING_LEVEL_ERROR == 3 && ORT_ENABLE_ALL == 99 && ORT_SEQUENTIAL == 0 && OrtDeviceAllocator == 0 &&
                  OrtMemTypeDefault == 0 && ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT == 1,
              "an enum value ysp/eye.h passes as a number changed");

int main(void) { return 0; }
