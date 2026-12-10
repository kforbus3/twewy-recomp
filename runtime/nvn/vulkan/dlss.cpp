// The executable's side of NVIDIA DLSS (runtime/nvn/dlss.h). Three builds of the same interface:
// - Windows: loads bros35_ngx.dll from the executable's folder if it is there (NVIDIA's NGX library is MSVC-only:
//   the DLL is built with tools/build_ngx_bridge_windows.bat). The executable needs no SDK and builds as before.
// - Linux with NGX_SDK=...: nvn/ngx/dlss_ngx.cpp is compiled in.
// - otherwise: stubs, and the menu doesn't offer DLSS.
#include "../dlss.h"
#include <stdio.h>
#include <string.h>

#if   defined(HAVE_DLSS)

#include "../ngx/dlss_ngx.cpp"

#else

bool dlss_compiled(void) { return false; }
bool dlss_available(void) { return false; }
const char *dlss_status(void) { return "not built in (make NGX_SDK=...)"; }
uint32_t dlss_instance_extensions(const char **, uint32_t) { return 0; }
uint32_t dlss_device_extensions(void *, void *, const char **, uint32_t) { return 0; }
void dlss_init(void *, void *, void *, void *, void *) {}
void dlss_shutdown(void *) {}
void dlss_set_log(void (*)(const char *)) {}
void dlss_jitter(uint32_t, uint32_t, float *x, float *y) { *x = *y = 0; }
bool dlss_evaluate(const DlssEval *) { return false; }

#endif
