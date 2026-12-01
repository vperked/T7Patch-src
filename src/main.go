//go:build windows && amd64

// Command t7patch builds the T7 Patch DLL for Call of Duty: Black Ops III.
//
// The patch itself is native C++ (hooks, the KiUserExceptionDispatcher crash
// handler and the Arxan bypass have to run on game threads, inside exception
// dispatch, without a managed runtime in the way). cgo compiles every .cpp/.c
// file in this directory with MinGW-w64 GCC and `-buildmode=c-shared` links
// them into a DLL. The exports (zbr_run_gamemode_lui, Unload, SetPlayerName,
// ...) are declared with __declspec(dllexport) in C++ and do not call into Go.
//
// Build:
//
//	go build -buildmode=c-shared -trimpath -ldflags "-s -w" -o build/T7Patch.dll ./src
//
// or run build.ps1 from the repository root.
package main

/*
#cgo CFLAGS: -O2 -Wall -Wno-attributes -Wno-unused-function
#cgo CXXFLAGS: -std=c++20 -O2 -Wall -Wno-attributes -Wno-unknown-pragmas -Wno-unused-variable
#cgo CXXFLAGS: -fno-strict-aliasing
#cgo CXXFLAGS: -D_CRT_SECURE_NO_WARNINGS -DWIN32_LEAN_AND_MEAN -DNOMINMAX
#cgo LDFLAGS: -static -static-libgcc -static-libstdc++ -lntdll
*/
import "C"

// main is required by -buildmode=c-shared but is never called.
func main() {}
