// AMD FSR 3 / FSR 4 through AMD's FSR SDK runtime (runtime/nvn/fsr.h). Windows: amd_fidelityfx_loader_vk.dll is
// loaded from the executable's folder if it is there, and its five C entry points (the FSR API) are all that's used:
// the executable needs nothing from the SDK to build but its MIT headers (third_party/ffx-api). Elsewhere: stubs.
//
// SDK 2.x details (2.4.0, the first with FSR 4 on Vulkan):
// - the Vulkan backend descriptor is FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK (FFX_API_BACKEND_ID_VK | 3; the
//   old type 3 only reaches the FSR 3.1.4 provider), and context creation carries the upscaler API version
//   (ffxCreateContextDescUpscaleVersion, FFX_UPSCALER_VERSION);
// - the version list names FSR 4 only when the query is given the device (a VkDeviceContext);
// - its shaders use 16-bit types, the Vulkan memory model and compute shader derivatives: device.c enables those
//   where the GPU has them (fsr_wants_device_features).
// Seen in i2kiselev/fm4-static-recomp issue #81 and AMD's docs (Kits/FidelityFX/docs/getting-started/ffx-api.md).
#include "../fsr.h"
#include <stdio.h>
#include <string.h>


bool fsr_compiled(void) { return false; }
bool fsr_available(int) { return false; }
const char *fsr_status(void) { return "AMD's FSR 3 / 4 runtime is for Windows only"; }
const char *fsr_version(int) { return ""; }
bool fsr_wants_device_features(void) { return false; }
void fsr_init(void *, void *, void *, void *) {}
void fsr_shutdown(void) {}
void fsr_jitter(uint32_t, uint32_t, float *x, float *y) { *x = *y = 0; }
bool fsr_evaluate(int, const DlssEval *, int, void *, uint32_t) { return false; }

