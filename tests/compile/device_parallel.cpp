/* Compile check: ysp/device.h's parallel transport as C++17 (v0.7.0). The
 * examples that use it are C, so nothing else builds it as C++. It refuses
 * a key of the other platform's form and returns 0; it opens no port.
 * ysp/parallel.h builds on Windows and Linux only: elsewhere this is
 * ysp/device.h alone. */
#if defined(_WIN32) || defined(__linux__)
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_PARALLEL_IMPLEMENTATION
#include "ysp/parallel.h"
#endif
#define YSP_DEVICE_IMPLEMENTATION
#include "ysp/device.h"

#include <string.h>

int main() {
#if defined(_WIN32) || defined(__linux__)
    static ypar_port port;
    static ydev_device dev;
    ydev_transport (*make)(ypar_port*) = ydev_parallel_transport;
    ydev_desc d;
    bool ok;
    memset(&d, 0, sizeof d);
    d.role = "trig";
    d.family = YBOX_PARALLEL;
#if defined(_WIN32)
    d.key = "parallel:/dev/parport0";
#else
    d.key = "parallel:0x378";
#endif
    d.device = 1;
    d.manual = true;
    d.transport = make(&port);
    ok = !ydev_open(&dev, &d) && strstr(ydev_error(&dev), "desc.key") != NULL;
    ydev_close(&dev);
    return ok ? 0 : 1;
#else
    return 0;
#endif
}
