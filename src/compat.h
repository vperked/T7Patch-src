#pragma once

// Small portability and safety helpers shared by every translation unit.
// Everything here compiles under both MSVC and MinGW-w64 GCC (the compiler
// cgo uses when the DLL is built with `go build -buildmode=c-shared`).

// Target Windows 10 APIs (SRW locks, GetTickCount64, ...). MinGW defaults to XP,
// and sets that default as soon as any standard header is included, so raise it
// even if this header is not the first one in the translation unit.
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(_MSC_VER)
#include <intrin.h>
#define T7_RETURN_ADDRESS() _ReturnAddress()
#else
#define T7_RETURN_ADDRESS() __builtin_return_address(0)
#endif

namespace t7
{
    // Scoped SRW lock guards. They replace hand-written Acquire/Release pairs,
    // which are easy to leave unbalanced on an early return.
    class ExclusiveLock
    {
    public:
        explicit ExclusiveLock(SRWLOCK& lock) : lock_(lock) { AcquireSRWLockExclusive(&lock_); }
        ~ExclusiveLock() { ReleaseSRWLockExclusive(&lock_); }
        ExclusiveLock(const ExclusiveLock&) = delete;
        ExclusiveLock& operator=(const ExclusiveLock&) = delete;

    private:
        SRWLOCK& lock_;
    };

    class SharedLock
    {
    public:
        explicit SharedLock(SRWLOCK& lock) : lock_(lock) { AcquireSRWLockShared(&lock_); }
        ~SharedLock() { ReleaseSRWLockShared(&lock_); }
        SharedLock(const SharedLock&) = delete;
        SharedLock& operator=(const SharedLock&) = delete;

    private:
        SRWLOCK& lock_;
    };

    // Copies a C string into a fixed-size buffer, truncating instead of
    // aborting the process (strcpy_s raises the invalid-parameter handler on
    // overflow, which inside the game is an instant crash). The destination is
    // always NUL-terminated when capacity is non-zero. Returns the copied length.
    inline std::size_t copy_string(char* destination, std::size_t capacity, const char* source)
    {
        if (!destination || capacity == 0)
            return 0;

        if (!source)
            source = "";

        std::size_t length = 0;
        while (length + 1 < capacity && source[length])
            ++length;

        std::memcpy(destination, source, length);
        destination[length] = '\0';
        return length;
    }

    template <std::size_t Capacity>
    inline std::size_t copy_string(char (&destination)[Capacity], const char* source)
    {
        return copy_string(destination, Capacity, source);
    }

    // Reads a value from an address that may be unmapped without relying on
    // compiler-specific structured exception handling (__try/__except).
    template <typename T>
    inline bool safe_read(std::uintptr_t address, T& value)
    {
        if (!address)
            return false;

        SIZE_T bytesRead = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address),
                   &value, sizeof(T), &bytesRead) &&
            bytesRead == sizeof(T);
    }

    // Writes bytes over (usually read-only) game memory and flushes the
    // instruction cache so patched code is picked up immediately.
    inline bool patch_bytes(std::uintptr_t address, const void* bytes, std::size_t size)
    {
        auto* target = reinterpret_cast<void*>(address);
        DWORD oldProtection = 0;
        if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &oldProtection))
            return false;

        std::memcpy(target, bytes, size);
        FlushInstructionCache(GetCurrentProcess(), target, size);

        DWORD ignored = 0;
        VirtualProtect(target, size, oldProtection, &ignored);
        return true;
    }

    template <typename T>
    inline bool patch_value(std::uintptr_t address, const T& value)
    {
        return patch_bytes(address, &value, sizeof(T));
    }

    // Replaces `size` bytes at `address` with NOPs.
    inline bool patch_nop(std::uintptr_t address, std::size_t size)
    {
        unsigned char nops[16];
        if (size > sizeof(nops))
            return false;
        std::memset(nops, 0x90, size);
        return patch_bytes(address, nops, size);
    }
}
