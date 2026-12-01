// cgo only compiles C files that sit directly in the package directory, so the
// vendored MinHook sources (third_party/minhook, BSD-2-Clause)
// are pulled in through this single translation unit.
//
// The Visual Studio project compiles those files directly instead.

#if defined(_WIN64) && !defined(_MSC_VER)

#include "../third_party/minhook/src/buffer.c"
#include "../third_party/minhook/src/hde/hde64.c"
#include "../third_party/minhook/src/trampoline.c"
#include "../third_party/minhook/src/hook.c"

#endif
