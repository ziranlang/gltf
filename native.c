/* Three links the model reader directly through gltf.h. The public inspect
   entry runs entirely in ZX and needs no native registration. */
#include "zx/runtime.h"

void zx_gltf_register(ZxRuntime *runtime, void *host) {
  (void)runtime;
  (void)host;
}
