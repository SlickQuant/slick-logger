// MIT License
//
// Copyright (c) 2025-2026 Slick Quant LLC
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.


@WARNING_MESSAGE@


#pragma once

#include <string>
#include <charconv>
#include <cmath>
#include <cstring>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <array>
#include <thread>
#include <atomic>
#include <bit>
#include <filesystem>
#include <cassert>
#include <memory>
#include <new>
#include <optional>
#include <functional>
#include <iostream>
#include <fstream>
#include <sstream>
#include <chrono>
#include <iomanip>
#include <ctime>
#include <format>
#include <utility>
#include <vector>
#include <deque>
#include <span>
#include <ranges>
#include <string_view>
#include <type_traits>
#include <system_error>
#include <tuple>
#include <slick/queue.hpp>

// For time functions on some platforms
#ifdef _WIN32
#include <time.h>
#endif

// Process id lookup, used to stamp entries in multi-process (shared memory) mode
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

// The CPU cycle counter TscTimestamper reads: compiler intrinsics only, no OS headers.
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
#include <intrin.h>
#elif defined(__x86_64__)
#include <x86intrin.h>
#include <cpuid.h>
#endif

// Stamp the producing thread id into every entry, for the %t pattern flag.
// Turning this off drops the per-call capture (one thread-local read) and
// leaves every entry carrying thread id 0. The LogEntry layout stays the same:
// the field is always reserved, so processes sharing a segment stay
// attach-compatible whatever each of them chose here.
#ifndef SLICK_LOGGER_ENABLE_THREAD_ID
#define SLICK_LOGGER_ENABLE_THREAD_ID 1
#endif

// Count entries a producer overwrote before the writer thread read them, reported as
// LogStats::entry_loss_count. Off by default. Costs the writer thread a compare per read
// and an atomic add per lossy read; producers pay nothing. See the note below.
#ifndef SLICK_LOGGER_ENABLE_LOSS_DETECTION
#define SLICK_LOGGER_ENABLE_LOSS_DETECTION 0
#endif

// Producers claim queue slots with a CAS on one shared reservation counter. When two
// threads log at the same instant only one CAS succeeds, and the loser retries. On by
// default, the loser first executes a pause/yield instruction. Off retries immediately,
// which can shave latency with few producers per core but hammers the contended cache
// line with many. A single producer thread never loses the race and never pays for it.
//
// Both switches change the queue type Logger holds, so every translation unit and every
// shared library sharing a Logger (Logger::set_instance) must agree on them. Processes
// sharing a segment need not: neither changes the shared-memory layout.
#ifndef SLICK_LOGGER_ENABLE_CPU_RELAX
#define SLICK_LOGGER_ENABLE_CPU_RELAX 1
#endif

// The OS thread id, for entries (%t) and for thread rings. Debuggers, `top -H`
// and ETW all show it, which is worth a little platform code over hashing
// std::thread::id. These are declared here instead of coming from <windows.h>,
// which this header keeps out of every translation unit that logs. The
// declarations are identical to the SDK's, so including <windows.h> before or
// after this is fine. FlushProcessWriteBuffers is the writer's side of the
// thread-ring park handshake; see detail::writer_barrier().
#if defined(_WIN32)
extern "C" __declspec(dllimport) unsigned long __stdcall GetCurrentThreadId(void);
extern "C" __declspec(dllimport) void __stdcall FlushProcessWriteBuffers(void);
// Process liveness for shared-memory mode; see detail::process_running().
struct _FILETIME;
extern "C" __declspec(dllimport) void* __stdcall OpenProcess(unsigned long, int, unsigned long);
extern "C" __declspec(dllimport) int __stdcall CloseHandle(void*);
extern "C" __declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void*, unsigned long);
extern "C" __declspec(dllimport) int __stdcall GetProcessTimes(void*, _FILETIME*, _FILETIME*, _FILETIME*, _FILETIME*);
extern "C" __declspec(dllimport) unsigned long __stdcall GetLastError(void);
#elif defined(__linux__)
#  include <sys/syscall.h> // SYS_gettid, __NR_membarrier
#  include <signal.h>      // kill(pid, 0)
#  include <cerrno>
#elif defined(__APPLE__)
#  include <pthread.h>
#  include <signal.h>
#  include <cerrno>
#  include <libproc.h>     // proc_pidinfo
#elif !defined(_WIN32)
#  include <signal.h>
#  include <cerrno>
#endif

#if defined(__SANITIZE_THREAD__)
#  define SLICK_LOGGER_TSAN 1
#elif defined(__has_feature)
#  if __has_feature(thread_sanitizer)
#    define SLICK_LOGGER_TSAN 1
#  endif
#endif
#ifndef SLICK_LOGGER_TSAN
#  define SLICK_LOGGER_TSAN 0
#endif

// Default for LogConfig::thread_rings, which the init() overloads without a
// LogConfig use too. 0 puts every thread back on the shared rings.
#ifndef SLICK_LOGGER_DEFAULT_THREAD_RINGS
#define SLICK_LOGGER_DEFAULT_THREAD_RINGS 1
#endif

#define SLICK_LOGGER_VERSION_MAJOR @slick-logger_VERSION_MAJOR@
#define SLICK_LOGGER_VERSION_MINOR @slick-logger_VERSION_MINOR@
#define SLICK_LOGGER_VERSION_PATCH @slick-logger_VERSION_PATCH@
#define SLICK_LOGGER_VERSION "@slick-logger_VERSION_MAJOR@.@slick-logger_VERSION_MINOR@.@slick-logger_VERSION_PATCH@"

#ifndef SLICK_LOGGER_MAX_ARGS
#define SLICK_LOGGER_MAX_ARGS 20
#endif

// Size of the inline per-entry process tag, including the terminating NUL.
// Stored inline rather than in the string ring because the ring is lossy: a tag
// written once at init would be silently overwritten when the ring wraps.
#ifndef SLICK_LOGGER_TAG_SIZE
#define SLICK_LOGGER_TAG_SIZE 16
#endif

#ifndef SLICK_LOGGER_ENABLE_SOURCE_LOCATION
#define SLICK_LOGGER_ENABLE_SOURCE_LOCATION 1
#endif

// For the few functions on the per-line path whose call costs more than their
// body, and which the optimizer will not inline on its own because they are big.
#if defined(_MSC_VER) && !defined(__clang__)
#define SLICK_LOGGER_FORCE_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define SLICK_LOGGER_FORCE_INLINE inline __attribute__((always_inline))
#else
#define SLICK_LOGGER_FORCE_INLINE inline
#endif

// For a rare branch whose body would otherwise be inlined into a hot caller and
// crowd out what that caller does on every line.
#if defined(_MSC_VER) && !defined(__clang__)
#define SLICK_LOGGER_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define SLICK_LOGGER_NOINLINE __attribute__((noinline))
#else
#define SLICK_LOGGER_NOINLINE
#endif

#ifndef SLICK_LOGGER_FILE_NAME
#if defined(__FILE_NAME__)
#define SLICK_LOGGER_FILE_NAME __FILE_NAME__
#else
#define SLICK_LOGGER_FILE_NAME slick::logger::detail::file_name_from_path(__FILE__)
#endif
#endif

namespace slick::logger {

namespace detail {

inline constexpr const char* file_name_from_path(const char* path) noexcept {
    if (!path) {
        return nullptr;
    }
    const char* file_name = path;
    for (const char* current = path; *current != '\0'; ++current) {
        if (*current == '/' || *current == '\\') {
            file_name = current + 1;
        }
    }
    return file_name;
}

/// "00" through "99", back to back: two digits per lookup.
inline constexpr char kDigitPairs[201] =
    "00010203040506070809101112131415161718192021222324"
    "25262728293031323334353637383940414243444546474849"
    "50515253545556575859606162636465666768697071727374"
    "75767778798081828384858687888990919293949596979899";

/**
 * @brief Write a value in [0, 99] as two ASCII digits, without division by 10.
 */
inline void write_2_digits(char* out, uint32_t value) noexcept {
    out[0] = kDigitPairs[value * 2];
    out[1] = kDigitPairs[value * 2 + 1];
}

/**
 * @brief Write microseconds in [0, 999999] as six ASCII digits.
 */
inline void write_6_digits(char* out, uint32_t value) noexcept {
    write_2_digits(out, value / 10000);
    write_2_digits(out + 2, (value / 100) % 100);
    write_2_digits(out + 4, value % 100);
}

/**
 * @brief Write a value in [0, 999] as three ASCII digits.
 */
inline void write_3_digits(char* out, uint32_t value) noexcept {
    out[0] = static_cast<char>('0' + value / 100);
    write_2_digits(out + 1, value % 100);
}

/**
 * @brief Write nanoseconds in [0, 999999999] as nine ASCII digits.
 */
inline void write_9_digits(char* out, uint32_t value) noexcept {
    out[0] = static_cast<char>('0' + value / 100000000);
    write_2_digits(out + 1, (value / 1000000) % 100);
    write_2_digits(out + 3, (value / 10000) % 100);
    write_2_digits(out + 5, (value / 100) % 100);
    write_2_digits(out + 7, value % 100);
}

/**
 * @brief Write the sub-second part of a timestamp to 3, 6 or 9 places
 * @param subsecond_ns Nanoseconds past the whole second, in [0, 999999999]
 */
SLICK_LOGGER_FORCE_INLINE void write_subsecond(char* out, uint32_t subsecond_ns, uint32_t digits) noexcept {
    switch (digits) {
        case 3:  write_3_digits(out, subsecond_ns / 1000000u); break;
        case 6:  write_6_digits(out, subsecond_ns / 1000u); break;
        default: write_9_digits(out, subsecond_ns); break;
    }
}

/// Most digits a uint32_t renders to, for sizing a line before it is written.
inline constexpr size_t kMaxUint32Digits = 10;
/// Most digits a uint64_t renders to.
inline constexpr size_t kMaxUint64Digits = 20;

/// write_uint_backward()'s loop, two digits per division, at the width of @p UInt.
template <typename UInt>
inline char* write_uint_backward_as(char* end, UInt value) noexcept {
    char* p = end;
    while (value >= 100) {
        const UInt quotient = value / 100;
        p -= 2;
        write_2_digits(p, static_cast<uint32_t>(value - quotient * 100));
        value = quotient;
    }
    if (value >= 10) {
        p -= 2;
        write_2_digits(p, static_cast<uint32_t>(value));
    } else {
        *--p = static_cast<char>('0' + value);
    }
    return p;
}

/// The 64-bit loop, out of line so that it does not bloat every caller.
SLICK_LOGGER_NOINLINE inline char* write_uint64_backward(char* end, uint64_t value) noexcept {
    return write_uint_backward_as(end, value);
}

/**
 * @brief Write @p value in decimal so that it ends just before @p end
 * @return Where the digits start. At most kMaxUint64Digits are written.
 *
 * Pids, line numbers, epoch seconds (until 2106) and most thread ids fit 32
 * bits, and a 32-bit division by a constant is a cheaper multiply than a 64-bit
 * one, so those take the inline path. Only a wider value reaches the other.
 */
inline char* write_uint_backward(char* end, uint64_t value) noexcept {
    if (value > UINT32_MAX) [[unlikely]] {
        return write_uint64_backward(end, value);
    }
    return write_uint_backward_as(end, static_cast<uint32_t>(value));
}

/**
 * @brief Append a value in decimal, without an intermediate std::string
 *
 * std::to_string() would allocate for anything past the small-string buffer and
 * then copy; this writes the digits straight into the caller's buffer.
 */
inline void append_uint(std::string& out, uint64_t value) {
    char buf[kMaxUint64Digits];
    char* const end = buf + sizeof(buf);
    const char* begin = write_uint_backward(end, value);
    out.append(begin, static_cast<size_t>(end - begin));
}

/**
 * @brief Grow a string to @p size without paying to initialize the new bytes
 *
 * The caller overwrites what it grew, so zero-filling it first is wasted work.
 * resize_and_overwrite() is C++23, but the major libraries ship the same member
 * to C++20 under a reserved name: MSVC's STL as _Resize_and_overwrite (the
 * public name is gated on /std:c++latest) and libstdc++ as a documented
 * __resize_and_overwrite extension. Each is detected rather than version-checked,
 * so a library without it simply falls through.
 *
 * The last resort is resize(), which zero-fills the growth (in practice, libc++
 * below C++23). That is correct, and one bulk memset beats a check per piece,
 * but the budget is a bound and not an exact size (a %P field reserves room for
 * a full tag), so on that path every line pays for a memset of its unused slack.
 *
 * A template only so the requires-expressions are SFINAE rather than hard errors.
 */
template <typename String>
void grow_uninitialized(String& s, size_t size) {
    constexpr auto keep_all = [](char*, size_t n) noexcept { return n; };
    if constexpr (requires { s.resize_and_overwrite(size, keep_all); }) {
        s.resize_and_overwrite(size, keep_all);
    } else if constexpr (requires { s._Resize_and_overwrite(size, keep_all); }) {
        s._Resize_and_overwrite(size, keep_all);
    } else if constexpr (requires { s.__resize_and_overwrite(size, keep_all); }) {
        s.__resize_and_overwrite(size, keep_all);
    } else {
        s.resize(size);
    }
}

/**
 * @brief Writes one log line straight into a std::string's storage
 *
 * The string is grown once, to an upper bound on the line, and every piece after
 * that is a memcpy through a cursor. std::string::append() instead checks the
 * capacity, moves the size and makes an out-of-line call per piece, and a line
 * is a dozen small pieces, so that bookkeeping outweighed the copying it
 * surrounded. finish() trims the string back to what was actually written.
 *
 * The bound is the caller's promise: nothing checks a put() against it. A piece
 * with no bound known up front, such as a CUSTOM timestamp that only strftime
 * can size, goes through append_unbounded() instead.
 */
class line_writer {
public:
    line_writer(std::string& out, size_t bound) : out_(out) { reserve_tail(out.size(), bound); }
    line_writer(const line_writer&) = delete;
    line_writer& operator=(const line_writer&) = delete;

    // Forced inline: every piece of every line comes through here, and most are
    // short enough that the call would cost more than the copy.
    SLICK_LOGGER_FORCE_INLINE void put(const char* data, size_t size) noexcept {
        assert(size <= static_cast<size_t>(end_ - cursor_));
        copy_bytes(cursor_, data, size);
        cursor_ += size;
    }
    SLICK_LOGGER_FORCE_INLINE void put(std::string_view text) noexcept { put(text.data(), text.size()); }
    void put(char c) noexcept {
        assert(cursor_ < end_);
        *cursor_++ = c;
    }
    void put_uint(uint64_t value) noexcept {
        char buf[kMaxUint64Digits];
        char* const end = buf + sizeof(buf);
        const char* begin = write_uint_backward(end, value);
        put(begin, static_cast<size_t>(end - begin));
    }

    /// Where the next byte goes, for code that renders in place and then advance()s.
    char* cursor() noexcept { return cursor_; }
    void advance(size_t size) noexcept {
        assert(size <= static_cast<size_t>(end_ - cursor_));
        cursor_ += size;
    }

    /// Position of the cursor within the string. Stays valid across
    /// append_unbounded(), which a raw pointer does not.
    size_t offset() const noexcept { return static_cast<size_t>(cursor_ - out_.data()); }

    /**
     * @brief Pad what was written since @p start out to @p width with spaces
     *
     * Never truncates: a field already that wide is left alone. The padding
     * must be in the budget, which is why a pattern counts every width in it.
     */
    void pad_from(size_t start, size_t width, bool left_align) noexcept {
        const size_t written = offset() - start;
        if (written >= width) {
            return;
        }
        const size_t pad = width - written;
        assert(pad <= static_cast<size_t>(end_ - cursor_));
        if (!left_align) {
            // The field is already at the tail, so this shifts only its own
            // bytes, not the line before it.
            char* field = out_.data() + start;
            std::memmove(field + pad, field, written);
            std::memset(field, ' ', pad);
        } else {
            std::memset(cursor_, ' ', pad);
        }
        cursor_ += pad;
    }

    /**
     * @brief Hand the string over for a piece with no upper bound
     * @param append Called with the string trimmed to what has been written
     *
     * Whatever budget was left is reserved again afterwards, so the rest of the
     * line needs no bound of its own. The piece itself was never counted in it.
     */
    template <typename Append>
    void append_unbounded(Append&& append) {
        const size_t remaining = static_cast<size_t>(end_ - cursor_);
        finish();
        append(out_);
        reserve_tail(out_.size(), remaining);
    }

    /// Trim the string to what was written. The writer must not be used after.
    void finish() { out_.resize(offset()); }

private:
    /**
     * @brief memcpy, with the short copies a line is mostly made of kept inline
     *
     * A level name, a bracket or a pattern literal is a handful of bytes, and
     * calling memcpy for one costs more than moving it: the call, then memcpy's
     * own dispatch on the size. Up to 16 bytes this is two overlapping loads and
     * stores instead, reading nothing outside [src, src + size).
     */
    static SLICK_LOGGER_FORCE_INLINE void copy_bytes(char* dst, const char* src, size_t size) noexcept {
        if (size > 16) {
            std::memcpy(dst, src, size);
        } else if (size >= 8) {
            uint64_t head, tail;
            std::memcpy(&head, src, 8);
            std::memcpy(&tail, src + size - 8, 8);
            std::memcpy(dst, &head, 8);
            std::memcpy(dst + size - 8, &tail, 8);
        } else if (size >= 4) {
            uint32_t head, tail;
            std::memcpy(&head, src, 4);
            std::memcpy(&tail, src + size - 4, 4);
            std::memcpy(dst, &head, 4);
            std::memcpy(dst + size - 4, &tail, 4);
        } else if (size != 0) {
            // 1 to 3 bytes: first, middle and last cover every case.
            dst[0] = src[0];
            dst[size / 2] = src[size / 2];
            dst[size - 1] = src[size - 1];
        }
    }

    void reserve_tail(size_t used, size_t bound) {
        grow_uninitialized(out_, used + bound);
        cursor_ = out_.data() + used;
        end_ = cursor_ + bound;
    }

    std::string& out_;
    char* cursor_ = nullptr;
    char* end_ = nullptr;
};

// Day and month names for the %a/%A/%b/%B pattern flags. Static ASCII tables
// rather than strftime: the C locale spellings are the only ones a log file
// should carry, and a table lookup keeps these flags as cheap as the rest.
inline constexpr size_t kMaxDayOrMonthName = 9;  // "Wednesday", "September"

inline std::string_view weekday_short(int wday) noexcept {
    static constexpr std::string_view kNames[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    return (wday >= 0 && wday < 7) ? kNames[wday] : "???";
}

inline std::string_view weekday_long(int wday) noexcept {
    static constexpr std::string_view kNames[7] = {"Sunday", "Monday", "Tuesday", "Wednesday",
                                                   "Thursday", "Friday", "Saturday"};
    return (wday >= 0 && wday < 7) ? kNames[wday] : "???";
}

inline std::string_view month_short(int mon) noexcept {
    static constexpr std::string_view kNames[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    return (mon >= 0 && mon < 12) ? kNames[mon] : "???";
}

inline std::string_view month_long(int mon) noexcept {
    static constexpr std::string_view kNames[12] = {"January", "February", "March", "April",
                                                    "May", "June", "July", "August",
                                                    "September", "October", "November", "December"};
    return (mon >= 0 && mon < 12) ? kNames[mon] : "???";
}

/**
 * @brief Length of the "YYYY-MM-DD HH:MM:SS" prefix cached per whole second.
 */
inline constexpr size_t kDateTimeLen = 19;
inline constexpr size_t kTimeOffset = 11;   // index of "HH" within the prefix
inline constexpr size_t kTimeLen = 8;       // "HH:MM:SS"

/**
 * @brief Broken-down time for one whole second, rendered once and reused.
 *
 * Cached per thread rather than per formatter: the contents do not depend on
 * the output format, so every sink writing on the logger's writer thread shares
 * a single localtime() call per second. thread_local keeps format_timestamp()
 * safe to call concurrently on a shared TimestampFormatter.
 */
struct second_cache {
    int64_t seconds = INT64_MIN;              // whole seconds since epoch, or INT64_MIN if empty
    char date_time[kDateTimeLen] = {};        // "YYYY-MM-DD HH:MM:SS"
    std::tm tm = {};                          // for CUSTOM formats, which still need put_time
};

/// localtime() into @p tm rather than a shared buffer, so any thread may call it.
inline bool to_local_tm(time_t time_val, std::tm& tm) noexcept {
#if defined(_WIN32)
    return localtime_s(&tm, &time_val) == 0;
#else
    return localtime_r(&time_val, &tm) != nullptr;
#endif
}

/**
 * @brief Return the cache filled for @p seconds, or nullptr if it cannot be converted.
 */
inline const second_cache* cached_second(int64_t seconds) noexcept {
    thread_local second_cache cache;
    if (cache.seconds != seconds) [[unlikely]] {
        std::tm tm;
        if (!to_local_tm(static_cast<time_t>(seconds), tm)) {
            return nullptr;
        }
        char* out = cache.date_time;
        const uint32_t year = static_cast<uint32_t>(tm.tm_year + 1900);
        write_2_digits(out, year / 100);
        write_2_digits(out + 2, year % 100);
        out[4] = '-';
        write_2_digits(out + 5, static_cast<uint32_t>(tm.tm_mon + 1));
        out[7] = '-';
        write_2_digits(out + 8, static_cast<uint32_t>(tm.tm_mday));
        out[10] = ' ';
        write_2_digits(out + 11, static_cast<uint32_t>(tm.tm_hour));
        out[13] = ':';
        write_2_digits(out + 14, static_cast<uint32_t>(tm.tm_min));
        out[16] = ':';
        write_2_digits(out + 17, static_cast<uint32_t>(tm.tm_sec));
        cache.tm = tm;
        cache.seconds = seconds;
    }
    return &cache;
}

/// The calling thread's OS thread id, asked of the OS on every call. Unique among
/// live threads, and the same in every module (exe, shared library) of the process.
inline uint64_t os_thread_id() noexcept {
#if defined(_WIN32)
    return ::GetCurrentThreadId();
#elif defined(__linux__)
    return static_cast<uint64_t>(::syscall(SYS_gettid));
#elif defined(__APPLE__)
    uint64_t tid = 0;
    ::pthread_threadid_np(nullptr, &tid);
    return tid;
#else
    // No portable OS thread id: a hash is still stable and unique among live
    // threads, it just will not match what a debugger shows.
    return std::hash<std::thread::id>{}(std::this_thread::get_id());
#endif
}

#if SLICK_LOGGER_ENABLE_THREAD_ID
/**
 * @brief This thread's OS thread id, resolved once per thread
 *
 * Stamped into every entry on the producing thread, so it costs one TLS read on
 * the logging path and nothing else.
 */
inline uint32_t current_thread_id() noexcept {
    thread_local const uint32_t id = static_cast<uint32_t>(os_thread_id());
    return id;
}
#endif

/**
 * @brief This process's id, resolved once
 *
 * Local-mode entries carry pid 0, so the %P pattern flag falls back to this to
 * print something meaningful rather than a bare zero.
 */
inline uint32_t current_process_id() noexcept {
    static const uint32_t id = []() noexcept -> uint32_t {
    #if defined(_WIN32)
        return static_cast<uint32_t>(::_getpid());
    #else
        return static_cast<uint32_t>(::getpid());
    #endif
    }();
    return id;
}

#if defined(_WIN32)
inline void* open_process(uint32_t pid, bool& denied) noexcept {
    void* const process = ::OpenProcess(0x1000 /* PROCESS_QUERY_LIMITED_INFORMATION */ | 0x00100000 /* SYNCHRONIZE */,
                                        0, pid);
    denied = !process && ::GetLastError() == 5; // ERROR_ACCESS_DENIED: it exists
    return process;
}

inline uint64_t process_creation_time(void* process) noexcept {
    uint64_t times[4] = {}; // FILETIMEs: creation, exit, kernel, user
    return ::GetProcessTimes(process, reinterpret_cast<_FILETIME*>(&times[0]), reinterpret_cast<_FILETIME*>(&times[1]),
                             reinterpret_cast<_FILETIME*>(&times[2]), reinterpret_cast<_FILETIME*>(&times[3]))
               ? times[0]
               : 0;
}
#elif defined(__linux__)
/// Fields of /proc/<pid>/stat: false when it cannot be read.
inline bool read_proc_stat(uint32_t pid, char& state, uint64_t& start_time) noexcept {
    char path[32];
    std::snprintf(path, sizeof(path), "/proc/%u/stat", pid);
    std::FILE* const file = std::fopen(path, "r");
    if (!file) {
        return false;
    }
    char text[1024];
    const size_t size = std::fread(text, 1, sizeof(text) - 1, file);
    std::fclose(file);
    text[size] = '\0';
    // The command (field 2) may hold spaces and parentheses: count from the last ')'.
    const char* at = std::strrchr(text, ')');
    if (!at) {
        return false;
    }
    ++at;
    for (int field = 3; field <= 22; ++field) {
        while (*at == ' ') {
            ++at;
        }
        if (field == 3) {
            state = *at;
        } else if (field == 22) {
            start_time = std::strtoull(at, nullptr, 10); // clock ticks since boot
            return true;
        }
        while (*at && *at != ' ') {
            ++at;
        }
    }
    return false;
}
#endif

/**
 * @brief When process @p pid started, or 0 when it is not running or the OS
 *        will not say. Paired with the pid it names one process: a pid the OS
 *        reuses comes back with another start time.
 */
inline uint64_t process_start_time(uint32_t pid) noexcept {
#if defined(_WIN32)
    bool denied;
    void* const process = open_process(pid, denied);
    if (!process) {
        return 0;
    }
    const uint64_t start = process_creation_time(process);
    ::CloseHandle(process);
    return start;
#elif defined(__linux__)
    char state = 0;
    uint64_t start = 0;
    return read_proc_stat(pid, state, start) ? start : 0;
#elif defined(__APPLE__)
    proc_bsdinfo info{};
    if (::proc_pidinfo(static_cast<int>(pid), PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != sizeof(info)) {
        return 0;
    }
    return uint64_t{info.pbi_start_tvsec} * 1000000 + info.pbi_start_tvusec;
#else
    (void)pid;
    return 0;
#endif
}

/// Whether @p pid is running and, when @p start_time is not 0, is the process
/// that started then. A process this one may not query counts as running.
inline bool process_running(uint32_t pid, uint64_t start_time) noexcept {
    if (pid == 0) {
        return false;
    }
#if defined(_WIN32)
    bool denied;
    void* const process = open_process(pid, denied);
    if (!process) {
        return denied;
    }
    bool running = ::WaitForSingleObject(process, 0) == 0x102; // WAIT_TIMEOUT: not signaled, so not exited
    if (running && start_time != 0) {
        const uint64_t start = process_creation_time(process);
        running = start == 0 || start == start_time;
    }
    ::CloseHandle(process);
    return running;
#else
    if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno != EPERM) {
        return false;
    }
#  if defined(__linux__)
    char state = 0;
    uint64_t start = 0;
    if (read_proc_stat(pid, state, start)) {
        if (state == 'Z' || state == 'X') {
            return false; // exited, not yet reaped
        }
        return start_time == 0 || start == start_time;
    }
    return true;
#  else
    const uint64_t start = start_time ? process_start_time(pid) : 0;
    return start == 0 || start == start_time;
#  endif
#endif
}

/**
 * @brief The broken-down time to render when localtime() fails
 *
 * TimestampFormatter falls back to "1970-01-01 00:00:00.000000" instead of
 * dropping the timestamp, so pattern date flags use the same placeholder. A
 * line showing a 1970 date from %q next to an empty %Y would be worse than
 * either on its own.
 */
inline const second_cache& epoch_fallback_cache() noexcept {
    static const second_cache fallback = []() noexcept {
        second_cache cache;
        std::memcpy(cache.date_time, "1970-01-01 00:00:00", kDateTimeLen);
        cache.seconds = 0;
        return cache;
    }();
    return fallback;
}

/// Traits of every ring the logger owns. read_last is dead weight for a log
/// queue, so it stays off; loss detection and the CAS backoff follow
/// SLICK_LOGGER_ENABLE_LOSS_DETECTION and SLICK_LOGGER_ENABLE_CPU_RELAX. Declared
/// here rather than inside Logger so a test can name the exact traits when it
/// attaches to a segment, without the type becoming supported public API.
struct logger_queue_traits : public slick::queue_traits {
    static constexpr bool enable_read_last = false;
    static constexpr bool enable_loss_detection = SLICK_LOGGER_ENABLE_LOSS_DETECTION != 0;
    static constexpr bool enable_cpu_relax = SLICK_LOGGER_ENABLE_CPU_RELAX != 0;
};

/// Logger::shutdown() destroys the shared queues it created, which is only safe
/// with slick-queue 2.3.0 or newer: before that, the creator's destructor
/// shm_unlink()ed the segment and stranded every process still attached.
/// remove_shm() arrived in the same release, so its presence identifies one.
template<typename Queue>
concept queue_keeps_segment_on_destroy = requires(const Queue& queue) { queue.remove_shm(); };
static_assert(queue_keeps_segment_on_destroy<slick::queue<char, logger_queue_traits>>,
              "slick-logger requires slick-queue 2.3.0 or newer");

// P0718's std::atomic<std::shared_ptr<T>>. Availability has to be tested before
// the type is ever named: libc++ ships no specialization, and naming it there
// instantiates the primary std::atomic template, which hard-errors on its
// is_trivially_copyable mandate rather than degrading into something usable.
#ifndef SLICK_LOGGER_HAS_ATOMIC_SHARED_PTR
#  if defined(__cpp_lib_atomic_shared_ptr) && __cpp_lib_atomic_shared_ptr >= 201711L
#    define SLICK_LOGGER_HAS_ATOMIC_SHARED_PTR 1
#  else
#    define SLICK_LOGGER_HAS_ATOMIC_SHARED_PTR 0
#  endif
#endif

// The shared_ptr atomic free functions are deprecated in C++20. Silenced at the
// one place they are named rather than in the build of every project that
// includes this header. The pragma wraps the template definition, which is where
// the diagnostic is anchored even though it fires on instantiation.
#if !SLICK_LOGGER_HAS_ATOMIC_SHARED_PTR
#  if defined(__clang__) || defined(__GNUC__)
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#  elif defined(_MSC_VER)
#    pragma warning(push)
#    pragma warning(disable : 4996)
#  endif
#endif

/**
 * @brief Atomic load and store of a std::shared_ptr
 *
 * The C++20 std::atomic<std::shared_ptr<T>> where the standard library provides
 * it, and the pre-C++20 free functions where it does not. libc++ is the case
 * that matters: it implements neither P0718 nor its feature-test macro.
 *
 * Both spellings carry the guarantee the statistics publish is built on: a
 * reader gets either the old pointer or the new one, never a torn read, and
 * whichever it gets stays alive for as long as it holds it. Neither is required
 * to be lock-free (MSVC and libc++ both take an internal lock), but nothing here
 * sits on the logging hot path, so the lock costs nothing that matters.
 *
 * The free functions are removed in C++26, which the fallback would care about
 * only on a libc++ new enough to compile as C++26 while still lacking P0718.
 */
template <typename T>
class atomic_shared_ptr {
public:
    atomic_shared_ptr() noexcept = default;
    atomic_shared_ptr(const atomic_shared_ptr&) = delete;
    atomic_shared_ptr& operator=(const atomic_shared_ptr&) = delete;

    std::shared_ptr<T> load(std::memory_order order) const noexcept {
#if SLICK_LOGGER_HAS_ATOMIC_SHARED_PTR
        return value_.load(order);
#else
        return std::atomic_load_explicit(&value_, order);
#endif
    }

    void store(std::shared_ptr<T> desired, std::memory_order order) noexcept {
#if SLICK_LOGGER_HAS_ATOMIC_SHARED_PTR
        value_.store(std::move(desired), order);
#else
        std::atomic_store_explicit(&value_, std::move(desired), order);
#endif
    }

private:
#if SLICK_LOGGER_HAS_ATOMIC_SHARED_PTR
    std::atomic<std::shared_ptr<T>> value_;
#else
    std::shared_ptr<T> value_;
#endif
};

#if !SLICK_LOGGER_HAS_ATOMIC_SHARED_PTR
#  if defined(__clang__) || defined(__GNUC__)
#    pragma GCC diagnostic pop
#  elif defined(_MSC_VER)
#    pragma warning(pop)
#  endif
#endif

} // namespace detail

/// Whether LogStats::entry_loss_count is tracked in this build, so a zero can be
/// told apart from "not counted". Follows SLICK_LOGGER_ENABLE_LOSS_DETECTION.
inline constexpr bool kLossDetectionEnabled = detail::logger_queue_traits::enable_loss_detection;

inline constexpr bool has_source_location(const char* file_name, uint32_t line) noexcept {
    return file_name && *file_name != '\0' && line != 0;
}

enum class LogLevel : uint8_t {
    L_TRACE = 0,
    L_DEBUG = 1,
    L_INFO = 2,
    L_WARN = 3,
    L_ERROR = 4,
    L_FATAL = 5,
    L_OFF = 6,
};

inline constexpr const char* to_string(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::L_TRACE: return "TRACE";
        case LogLevel::L_DEBUG: return "DEBUG";
        case LogLevel::L_INFO:  return "INFO";
        case LogLevel::L_WARN:  return "WARN";
        case LogLevel::L_ERROR: return "ERROR";
        case LogLevel::L_FATAL: return "FATAL";
        case LogLevel::L_OFF:   return "OFF";
        default:              return "UNKNOWN";
    }
}

/**
 * @brief One-character level name, for the %L pattern flag
 */
inline constexpr const char* to_short_string(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::L_TRACE: return "T";
        case LogLevel::L_DEBUG: return "D";
        case LogLevel::L_INFO:  return "I";
        case LogLevel::L_WARN:  return "W";
        case LogLevel::L_ERROR: return "E";
        case LogLevel::L_FATAL: return "F";
        case LogLevel::L_OFF:   return "O";
        default:              return "?";
    }
}

inline LogLevel to_log_level(std::string_view level_str) {
    if (level_str == "TRACE" || level_str == "trace") return LogLevel::L_TRACE;
    if (level_str == "DEBUG" || level_str == "debug") return LogLevel::L_DEBUG;
    if (level_str == "INFO" || level_str == "info")  return LogLevel::L_INFO;
    if (level_str == "WARN" || level_str == "warn")  return LogLevel::L_WARN;
    if (level_str == "ERROR" || level_str == "error") return LogLevel::L_ERROR;
    if (level_str == "FATAL" || level_str == "fatal") return LogLevel::L_FATAL;
    if (level_str == "OFF" || level_str == "off")   return LogLevel::L_OFF;
    throw std::invalid_argument("Invalid log level string: " + std::string(level_str));
}

/**
 * @brief Class to format timestamps in various formats
 */
class TimestampFormatter {
public:
    enum class Format {
        DEFAULT,          // 2024-08-26 15:30:45
        WITH_MICROSECONDS, // 2024-08-26 15:30:45.123456
        WITH_MILLISECONDS, // 2024-08-26 15:30:45.123
        ISO8601,          // 2024-08-26T15:30:45.123456Z
        TIME_ONLY,        // 15:30:45.123456
        CUSTOM            // User-defined format
    };

    TimestampFormatter(Format fmt = Format::WITH_MICROSECONDS) : format_(fmt) {}
    
    TimestampFormatter(const std::string& custom_format)
        : format_(Format::CUSTOM), custom_format_(custom_format),
          custom_segments_(split_custom_format(custom_format)) {}

    /**
     * @brief Append the timestamp to @p out
     *
     * Appending into a buffer the caller reuses is what keeps a steady-state
     * call free of allocations. format_timestamp() is this plus a string to put
     * the result in; a sink rendering a whole line goes through write() instead.
     */
    void append_timestamp(std::string& out, uint64_t timestamp_ns) const {
        if (is_unbounded()) {
            append_unbounded(out, timestamp_ns);
            return;
        }
        char buf[kMaxBoundedLength];
        out.append(buf, write_bounded(buf, timestamp_ns));
    }

    /**
     * @brief Write the timestamp as one piece of a line being rendered
     *
     * Takes write_bound() bytes of the writer's budget, or none for a CUSTOM
     * format, which strftime sizes and which therefore goes around the budget.
     */
    void write(detail::line_writer& out, uint64_t timestamp_ns) const {
        if (is_unbounded()) {
            out.append_unbounded([&](std::string& s) { append_unbounded(s, timestamp_ns); });
            return;
        }
        out.advance(write_bounded(out.cursor(), timestamp_ns));
    }

    /// What write() takes out of a line_writer's budget.
    size_t write_bound() const noexcept { return is_unbounded() ? 0 : kMaxBoundedLength; }

    /// The allocating form, for a caller that wants a string of its own.
    std::string format_timestamp(uint64_t timestamp_ns) const {
        std::string out;
        append_timestamp(out, timestamp_ns);
        return out;
    }

    /**
     * @brief An upper bound on what append_timestamp() writes, for reserve()
     *
     * Exact for the built-in formats; ISO8601 is the longest, at 27 characters.
     * A CUSTOM format expands through strftime, so there this is only an
     * estimate, which is fine because reserve() only takes a hint.
     */
    size_t max_length() const noexcept {
        return format_ == Format::CUSTOM ? custom_format_.size() + 32 : kMaxBoundedLength;
    }

private:
    /// Longest built-in rendering: ISO8601, "YYYY-MM-DDTHH:MM:SS.ffffffZ".
    static constexpr size_t kMaxBoundedLength = 27;
    static constexpr std::string_view kFallback = "1970-01-01 00:00:00.000000";

    /// A CUSTOM format with segments to expand, whose length only strftime knows.
    bool is_unbounded() const noexcept { return !custom_segments_.empty(); }

    /**
     * @brief Render any format but an unbounded CUSTOM one into @p out
     * @param out Room for at least kMaxBoundedLength characters
     * @return The number of characters written
     */
    size_t write_bounded(char* out, uint64_t timestamp_ns) const noexcept {
        using namespace detail;

        // Whole seconds select the cached "YYYY-MM-DD HH:MM:SS" prefix; only the
        // sub-second digits have to be written per call.
        const int64_t seconds = static_cast<int64_t>(timestamp_ns / 1000000000ULL);
        const uint32_t us = static_cast<uint32_t>((timestamp_ns / 1000ULL) % 1000000ULL);

        const second_cache* cache = cached_second(seconds);
        if (!cache) [[unlikely]] {
            std::memcpy(out, kFallback.data(), kFallback.size());
            return kFallback.size();
        }

        switch (format_) {
        case Format::WITH_MICROSECONDS:
            std::memcpy(out, cache->date_time, kDateTimeLen);
            out[19] = '.';
            write_6_digits(out + 20, us);
            return 26;

        case Format::WITH_MILLISECONDS:
            std::memcpy(out, cache->date_time, kDateTimeLen);
            out[19] = '.';
            write_2_digits(out + 20, us / 10000);
            out[22] = static_cast<char>('0' + (us / 1000) % 10);
            return 23;

        case Format::ISO8601:
            std::memcpy(out, cache->date_time, kDateTimeLen);
            out[10] = 'T';
            out[19] = '.';
            write_6_digits(out + 20, us);
            out[26] = 'Z';
            return 27;

        case Format::TIME_ONLY:
            std::memcpy(out, cache->date_time + kTimeOffset, kTimeLen);
            out[8] = '.';
            write_6_digits(out + 9, us);
            return 15;

        case Format::DEFAULT:
        case Format::CUSTOM:  // only an empty one gets here
            break;
        }
        std::memcpy(out, cache->date_time, kDateTimeLen);
        return kDateTimeLen;
    }

    void append_unbounded(std::string& out, uint64_t timestamp_ns) const {
        const detail::second_cache* cache =
            detail::cached_second(static_cast<int64_t>(timestamp_ns / 1000000000ULL));
        if (!cache) [[unlikely]] {
            out += kFallback;
            return;
        }
        append_custom(out, cache->tm, static_cast<uint32_t>((timestamp_ns / 1000ULL) % 1000000ULL));
    }

    /**
     * @brief Render a CUSTOM format: one strftime per segment, %f between them
     *
     * Allocation-free in the steady state. The format was split at every %f when
     * it was set, so nothing here parses it. The microseconds are written
     * unpadded ("123", not "000123"), which is what %f has always meant on this
     * path.
     */
    void append_custom(std::string& out, const std::tm& tm, uint32_t us) const {
        bool first = true;
        for (const std::string& segment : custom_segments_) {
            if (!first) {
                detail::append_uint(out, us);
            }
            first = false;
            append_strftime(out, segment, tm);
        }
    }

    /**
     * @brief Append one strftime() expansion, through a stack buffer
     *
     * strftime() returns 0 both for "did not fit" and for "expanded to nothing".
     * A zero cannot simply be taken for empty, or a format too long for the
     * buffer would render as nothing at all. The fast path is one call into a
     * stack buffer; anything that does not fit there goes to grow_strftime(),
     * which tells the two cases apart.
     */
    static void append_strftime(std::string& out, const std::string& format, const std::tm& tm) {
        if (format.empty()) {
            return;
        }
        // Wide enough that no realistic timestamp format reaches the growing path.
        char buf[256];
        if (const size_t written = std::strftime(buf, sizeof(buf), format.c_str(), &tm)) {
            out.append(buf, written);
            return;
        }
        grow_strftime(out, format, tm);
    }

    /**
     * @brief Expand a format too long for the stack buffer, doubling until it fits
     *
     * Reached only by a format whose expansion needs 256 bytes or more, so this is
     * where the allocations live rather than on the per-line path.
     *
     * A sentinel byte in front of the format is what makes growing terminable: the
     * expansion can no longer be empty, so a 0 return means "too small" and only
     * that, and the buffer can be doubled until strftime() succeeds. The sentinel
     * leads rather than trails so that it cannot be read as part of a conversion
     * the format ends on.
     *
     * The cap is the guard against the one case no buffer size fixes: a format
     * strftime() rejects outright returns 0 however much room it is given.
     */
    static void grow_strftime(std::string& out, const std::string& format, const std::tm& tm) {
        // 1 MiB of expanded timestamp is a mistake in the format, not a timestamp.
        constexpr size_t kMaxExpansion = size_t{1} << 20;
        std::string probe;
        probe.reserve(format.size() + 1);
        probe += '\x01';
        probe += format;

        std::vector<char> spacious;
        for (size_t capacity = 512; capacity <= kMaxExpansion; capacity *= 2) {
            spacious.assign(capacity, '\0');
            const size_t written = std::strftime(spacious.data(), capacity, probe.c_str(), &tm);
            if (written) {
                // written counts the sentinel, which is not part of the timestamp.
                out.append(spacious.data() + 1, written - 1);
                return;
            }
        }
    }

    /**
     * @brief Split a CUSTOM format at every %f, once, when the format is set
     *
     * The microseconds belong between consecutive segments, so a format with no
     * %f yields a single segment and never pays for one. "%%" is stepped over
     * whole, which is why the literal percent in "%%f" is not taken for the flag.
     * Empty for an empty format, which means "use the built-in layout".
     */
    static std::vector<std::string> split_custom_format(const std::string& format) {
        std::vector<std::string> segments;
        if (format.empty()) {
            return segments;
        }
        size_t start = 0;
        for (size_t i = 0; i + 1 < format.size(); ) {
            if (format[i] != '%') {
                ++i;
            } else if (format[i + 1] == 'f') {
                segments.push_back(format.substr(start, i - start));
                i += 2;
                start = i;
            } else {
                i += 2; // "%%", or a conversion strftime handles itself
            }
        }
        segments.push_back(format.substr(start));
        return segments;
    }

    Format format_;
    std::string custom_format_;
    // custom_format_ split at every %f, once, when it was set. Rendering walks the
    // segments and writes the microseconds between them, so a CUSTOM line does
    // not allocate. An ostringstream would allocate twice per line, once for a
    // copy of the format string and once for the result.
    std::vector<std::string> custom_segments_;
};

enum class ArgType : uint8_t {
    BOOL,
    CHAR,
    U_CHAR,
    WCHAR,
    INT8_T,
    INT16_T,
    INT32_T,
    INT64_T,
    UINT8_T,
    UINT16_T,
    UINT32_T,
    UINT64_T,
    FLOAT,
    DOUBLE,
    PTR,             // pointer types
    STRING_LITERAL,  // const char*: safe to store the pointer
    STRING_DYNAMIC,  // std::string: stored in a separate queue
    // New values must be appended here. Shared-memory producers and collectors
    // can be built against different revisions of this header, and they agree on
    // argument types by numeric value.
    BLOB             // raw bytes: copied into the string queue, length is authoritative
};

/**
 * @brief Largest payload the string ring accepts in a single reservation
 *
 * slick-queue packs the reservation size into 16 bits, so a longer reservation
 * would corrupt the write cursor. Strings and binary payloads are truncated to
 * this length instead.
 *
 * To log more than this, pass the payload as several arguments of a single log
 * call:
 *
 * @code
 * LOG_SINK_INFO(sink, "{}{}", as_binary(p, kMaxPayloadBytes),
 *                             as_binary(p + kMaxPayloadBytes, rest));
 * @endcode
 *
 * A BinarySink writes an entry's payloads back to back with nothing between
 * them, so the file is byte-identical to the unsplit buffer. Spreading the
 * chunks over separate log calls does not work: the queue is multi-producer, so
 * another thread's entry can land between them and interleave the two payloads.
 * One entry is the unit of atomicity, which caps a payload at
 * SLICK_LOGGER_MAX_ARGS * kMaxPayloadBytes.
 */
inline constexpr uint32_t kMaxPayloadBytes = 65534;
static_assert(kMaxPayloadBytes < 0x10000, "kEntrySpilled keeps a route in the high half of a string length");

/**
 * @brief Default minimum footprint, in bytes, of one string ring reservation
 *
 * slick-queue keeps a 16-byte control slot per reservation unit, so a byte ring
 * with one unit per byte carries 16x its size in control (256 MB for the default
 * 16 MB ring). 64 cuts that to a quarter of the ring and puts every reservation
 * on its own cache line, so producers copying strings concurrently never share
 * one. The cost is that a string shorter than 64 bytes still consumes 64, which
 * bounds the ring at string_buffer_size / 64 resident strings. See
 * LogConfig::string_items_per_slot.
 */
inline constexpr uint32_t kDefaultStringItemsPerSlot = 64;

/**
 * @brief Non-owning view over raw bytes to be logged verbatim
 *
 * Build one with as_binary(). The bytes are copied into the logger's string ring
 * while the LOG_* call runs, so the source buffer only has to stay alive for the
 * duration of that call. BinarySink writes them out untouched; text sinks render
 * them as hex.
 */
struct BinaryView {
    const std::byte* data = nullptr;
    uint32_t size = 0;
};

/**
 * @brief View raw bytes as a loggable binary payload
 * @param data Start of the payload
 * @param size Payload length in bytes; truncated to kMaxPayloadBytes
 */
inline BinaryView as_binary(const void* data, size_t size) noexcept {
    if (!data || size == 0) {
        return {};
    }
    return BinaryView{static_cast<const std::byte*>(data),
                      static_cast<uint32_t>(std::min<size_t>(size, kMaxPayloadBytes))};
}

/**
 * @brief View a contiguous range of trivially copyable elements as a binary payload
 *
 * Covers std::vector, std::array, std::span and C arrays. The element bytes are
 * taken as-is, so padding inside the element type is logged too.
 */
template<typename R>
    requires std::ranges::contiguous_range<R> &&
             std::is_trivially_copyable_v<std::ranges::range_value_t<R>>
inline BinaryView as_binary(const R& range) noexcept {
    return as_binary(std::ranges::data(range),
                     std::ranges::size(range) * sizeof(std::ranges::range_value_t<R>));
}

// Whether `_Float128` is usable as a type name in C++.
//
// It is a distinct type from `__float128` on GCC, and libstdc++ can hand it to a
// format-arg visitor, so it cannot simply be dropped. It needs its own feature
// test though: `__SIZEOF_FLOAT128__` says the target has a 128-bit float, not
// that this spelling exists. Clang defines that macro on x86-64 yet has no
// `_Float128` in C++ mode, and GCC only accepts it in C++ from version 13.
#ifndef SLICK_LOGGER_HAS_FLOAT128_T
#  if defined(__STDCPP_FLOAT128_T__) || \
      (defined(__GNUC__) && !defined(__clang__) && !defined(__INTEL_COMPILER) && __GNUC__ >= 13)
#    define SLICK_LOGGER_HAS_FLOAT128_T 1
#  else
#    define SLICK_LOGGER_HAS_FLOAT128_T 0
#  endif
#endif

#ifdef __SIZEOF_INT128__
namespace detail {
// __int128 is a GCC/Clang extension. Use these aliases: __extension__ keeps -Wpedantic quiet.
__extension__ typedef __int128 int128_t;
__extension__ typedef unsigned __int128 uint128_t;
} // namespace detail
#endif

namespace detail {
/// Rendered text of the std::format_args arguments that arrive as a handle, one slot per
/// argument. Allocated on first use, owned by the caller so the views it yields outlive the
/// unpack.
using rendered_format_args = std::unique_ptr<std::string[]>;
} // namespace detail

// True for the target's 128-bit binary floating point types, and false (rather
// than ill-formed) wherever they do not exist. Keeping the preprocessor here
// instead of inside the if-constexpr chain matters: an ill-formed condition
// there stops the chain from discarding later branches, which is what made the
// `_Float128` spelling break every translation unit under clang.
template<typename T>
inline constexpr bool is_float128_v =
#if defined(__SIZEOF_FLOAT128__)
    std::is_same_v<T, __float128>
#  if SLICK_LOGGER_HAS_FLOAT128_T
    || std::is_same_v<T, _Float128>
#  endif
    ;
#else
    false;
#endif

// True when Args... is exactly one type convertible to std::format_args, which
// is how log_to_sink detects the pre-built format_args overload.
// std::make_format_args() returns an implementation-defined store type
// (e.g. std::_Format_arg_store on MSVC) that converts to std::format_args,
// so we check convertibility rather than exact type identity.
template<typename... Args>
inline constexpr bool is_single_format_args_v =
    sizeof...(Args) == 1 &&
    (std::is_convertible_v<std::decay_t<Args>, std::format_args> || ...);

/**
 * @brief Where a Logger's ring buffers live and what role it plays
 *
 * Local:           process-private heap queues; the logger owns a writer thread and sinks.
 * SharedProducer:  queues live in named shared memory; the logger only enqueues entries.
 *                  It has no writer thread and no sinks; a collector process owns those.
 * SharedCollector: queues live in named shared memory; this logger owns the writer thread
 *                  and the sinks, and drains entries produced by every attached process
 *                  (including its own).
 */
enum class QueueMode : uint8_t {
    Local,
    SharedProducer,
    SharedCollector
};

/**
 * @brief Per-entry flags stored in LogEntry::flags
 */
// String references in this entry are ring-buffer indices, not addresses.
// Set by producers whose queues live in shared memory, because the segment maps
// at a different base address in every process.
inline constexpr uint8_t kEntryOffsets = 0x01;
// The entry carries a valid source file/line. Needed as an explicit flag because
// ring index 0 is a legitimate string reference and cannot double as a null sentinel.
inline constexpr uint8_t kEntryHasSourceLocation = 0x02;
// The format is a string literal referenced in place: fixed text at a fixed
// address, so a parse of it holds for every entry that carries it. Never set
// alongside kEntryOffsets, because a format copied into a ring has no fixed
// address.
inline constexpr uint8_t kEntryStaticFormat = 0x04;
// Spilled from a full thread ring into the shared queue. Sinks never see this
// flag. The entry carries a route to the ring it waits for until the writer
// thread takes the route out. Local mode keeps the route in pid, which it sets
// to 0 anyway. In shared memory pid stays the producer's, so a replay still
// names the producer after its registry slot is freed or reused. There the
// route goes in the high halves of format.length and file.length, which a
// string in the shared string ring never uses (see kMaxPayloadBytes).
inline constexpr uint8_t kEntrySpilled = 0x08;

#pragma pack(push, 1)
/**
 * @brief Reference to a string, either by address or by ring-buffer index
 *
 * In Local mode `ptr` addresses either a string literal in the caller's read-only
 * data or a copy inside the process-private string ring. In shared-memory mode
 * `offset` holds the slick-queue reserve index of a copy inside the shared string
 * ring, which the collector resolves against its own mapping of that segment.
 */
struct StringRef {
    union {
        const char* ptr;    // Pointer to string data (entry without kEntryOffsets)
        uint64_t offset;    // String ring reserve index (entry with kEntryOffsets)
    };
    uint32_t length;    // String length; 0 means "NUL-terminated, length unknown"

    // Deliberately left as an aggregate with no user-provided constructors:
    // LogArgument stores a StringRef inside a union, and any non-trivial default
    // constructor here would delete that union's (and therefore LogEntry's)
    // default constructor. Build one with braces, e.g. StringRef{{"text"}, 4}: the
    // inner braces are the union, which clang's -Wmissing-braces wants spelled out.
};

struct LogArgument {
    ArgType type;
    union {
        bool b;
        char c;
        unsigned char uc;
        wchar_t wc;
        int8_t i8;
        int16_t i16;
        int32_t i32;
        int64_t i64;
        uint8_t u8;
        uint16_t u16;
        uint32_t u32;
        uint64_t u64;
        float f;
        double d;
        void* ptr;             // For pointer types
        const char* literal_ptr;  // For string literals
        StringRef dynamic_str;    // For dynamic strings
    } value;
};

struct LogEntry {
    StringRef format; // Format string
    uint64_t timestamp; // nanoseconds since epoch
    StringRef file{}; // Source file name captured by LOG_* macros
    uint32_t pid = 0; // Producing process id; 0 in single-process (Local) mode
    // Always present, even where SLICK_LOGGER_ENABLE_THREAD_ID is off and it stays
    // 0: the layout is the shared-memory contract, so the option must not move it.
    uint32_t thread_id = 0; // Producing thread id; see detail::current_thread_id()
    uint32_t line = 0; // Source line captured by LOG_* macros
    int sink_index = -1; // Optional sink index, logged by that sink only
    LogLevel level;
    uint8_t flags = 0; // kEntryOffsets / kEntryHasSourceLocation / kEntryStaticFormat / kEntrySpilled
    uint8_t arg_count = 0; // Number of arguments
    char tag[SLICK_LOGGER_TAG_SIZE] = {}; // NUL-padded producer tag; empty in Local mode
    LogArgument args[SLICK_LOGGER_MAX_ARGS];

    // Sinks always receive entries whose string references have been resolved to
    // addresses, so these accessors are safe from any sink implementation.
    const char* format_ptr() const noexcept { return format.ptr; }
    const char* file_name() const noexcept { return file.ptr; }
};
#pragma pack(pop)

inline constexpr bool has_source_location(const LogEntry& entry) noexcept {
    return (entry.flags & kEntryHasSourceLocation) != 0;
}

namespace detail {

/**
 * @brief Length of a NUL-padded LogEntry::tag, without a strnlen() call
 *
 * strnlen() is an out-of-line CRT call, and on MSVC it cost more than the rest
 * of the pid-and-tag field put together. The tag is a fixed-size array, so it is
 * read eight bytes at a time instead, and the first zero byte found with the
 * has-zero-byte bit trick: its lowest set bit is always the first zero, since a
 * false positive can only come from a borrow out of a real zero below it. Bytes
 * past the last whole word, and every byte on a big-endian target, are checked
 * one at a time.
 */
inline size_t tag_length(const char* tag) noexcept {
    constexpr size_t kSize = SLICK_LOGGER_TAG_SIZE;
    size_t offset = 0;
    if constexpr (std::endian::native == std::endian::little) {
        for (; offset + 8 <= kSize; offset += 8) {
            uint64_t word;
            std::memcpy(&word, tag + offset, 8);
            const uint64_t zero_bytes = (word - 0x0101010101010101ull) & ~word & 0x8080808080808080ull;
            if (zero_bytes != 0) {
                return offset + static_cast<size_t>(std::countr_zero(zero_bytes)) / 8;
            }
        }
    }
    while (offset < kSize && tag[offset] != '\0') {
        ++offset;
    }
    return offset;
}

/**
 * @brief The message of the entry being dispatched, formatted at most once
 *
 * An entry's message, and whether it formatted cleanly, depend on the entry
 * alone, yet every text sink needs them. The logger keeps one of these for the
 * entry it is handing to its sinks: the first sink that needs the message
 * formats it here, and every later sink reuses it. A sink that never needs the
 * message (a binary sink, or a pattern that renders neither %v nor a level)
 * never causes it to be formatted at all.
 */
struct dispatch_message {
    const LogEntry* entry = nullptr;  ///< the entry being dispatched
    std::string text;                 ///< its message, once formatted; reused across entries
    bool formatted = false;           ///< whether text holds entry's message yet
    bool good = true;                 ///< false if the message could not be formatted
};

/// The dispatch_message of the entry this thread is dispatching, or null when
/// it is not dispatching one, as when a sink is written to directly.
inline dispatch_message*& current_dispatch() noexcept {
    thread_local dispatch_message* current = nullptr;
    return current;
}

/**
 * @brief Makes @p message the current dispatch for one entry, for its scope
 *
 * Reset per entry rather than recognized by address alone: entries from shared
 * memory are all rebased into the same scratch LogEntry, so consecutive entries
 * share an address and only this reset tells them apart.
 */
class dispatch_scope {
public:
    dispatch_scope(dispatch_message& message, const LogEntry& entry) noexcept
        : previous_(current_dispatch()) {
        message.entry = &entry;
        message.formatted = false;
        current_dispatch() = &message;
    }
    ~dispatch_scope() { current_dispatch() = previous_; }
    dispatch_scope(const dispatch_scope&) = delete;
    dispatch_scope& operator=(const dispatch_scope&) = delete;

private:
    dispatch_message* previous_;
};

} // namespace detail

/**
 * @brief A log line layout, compiled once from an spdlog-style pattern string
 *
 * Controls the whole line, not just the timestamp: which fields appear, in what
 * order, how wide, and which part of a console line is colored.
 *
 * @code
 * sink->set_pattern("%T.%e %^%-5l%$ [%s:%#] %v");
 * // 14:02:11.481 INFO  [main.cpp:81] work item 1 of 4
 * @endcode
 *
 * The pattern is parsed exactly once, here, into a flat vector of ops. Rendering
 * walks that vector and appends into a buffer the caller owns, so a log line
 * costs no parsing and no allocation. Every date and time flag reads the
 * per-second cache behind detail::cached_second(), and the weekday/month names
 * come from static tables. Nothing on this path uses strftime, put_time, an
 * ostringstream or the locale.
 *
 * Supported flags:
 *
 * | Flag        | Renders                                                     |
 * |-------------|-------------------------------------------------------------|
 * | `%v`        | the formatted message                                        |
 * | `%l` / `%L` | level name / single-letter level                             |
 * | `%t`        | producing thread id (needs SLICK_LOGGER_ENABLE_THREAD_ID)     |
 * | `%P`        | producing process id                                         |
 * | `%k`        | producer tag (slick extension; empty outside shared memory)   |
 * | `%n`        | sink name                                                    |
 * | `%s` `%#` `%@` | source basename / line / `basename:line`                  |
 * | `%Y` `%y` `%m` `%d` | year (4/2 digit), month, day                         |
 * | `%H` `%I` `%M` `%S` `%p` | hour (24/12), minute, second, AM-PM              |
 * | `%e` `%f` `%F` | milli-, micro-, nanoseconds, zero padded to 3/6/9        |
 * | `%T` `%D` `%c` | `HH:MM:SS`, `MM/DD/YY`, `Www Mmm DD HH:MM:SS YYYY`       |
 * | `%a` `%A` `%b` `%B` | `Mon` / `Monday` / `Jan` / `January`                 |
 * | `%E`        | seconds since the epoch                                      |
 * | `%^` `%$`   | begin / end the colored range (console sinks only)            |
 * | `%%`        | a literal `%`                                                |
 * | `%+`        | the built-in layout, byte for byte                           |
 * | `%q`        | the sink's configured TimestampFormatter (slick extension)    |
 *
 * A flag may carry a minimum width and alignment, as `%-8l` (left aligned, padded
 * to 8) or `%8l` (right aligned). A field wider than its width is never truncated.
 *
 * An unknown or unsupported flag throws std::invalid_argument rather than
 * rendering as nothing, so a typo surfaces at configuration time.
 */
class PatternFormatter {
public:
    /// Largest minimum-width a flag may request.
    static constexpr uint32_t kMaxFieldWidth = 64;

    /// An empty formatter, meaning "use the built-in layout".
    PatternFormatter() = default;

    /// @throws std::invalid_argument if @p pattern contains an unknown flag
    explicit PatternFormatter(std::string_view pattern) { compile(pattern); }

    bool empty() const noexcept { return ops_.empty(); }
    const std::string& pattern() const noexcept { return pattern_; }

    /// True if the pattern delimits its own colored range with %^ / %$.
    bool has_color_range() const noexcept { return has_color_range_; }

    /**
     * @brief True if rendering needs the formatted message
     *
     * False lets a caller skip the whole std::format pass for a pattern that
     * renders neither the message nor a level. The level is only known to be
     * ERROR once formatting the message has been attempted, so a pattern that
     * shows a level still has to pay for it.
     */
    bool needs_message() const noexcept { return needs_message_; }

    /**
     * @brief Everything a pattern can render that does not live in the LogEntry
     */
    struct Context {
        std::string_view message;      ///< already-formatted message body
        /// The level the line reports, which is L_ERROR when the message could
        /// not be formatted regardless of what the entry was logged at. Every
        /// level-rendering flag must read this rather than LogEntry::level, so
        /// %l and %L can never disagree about the same line.
        LogLevel level = LogLevel::L_ERROR;
        std::string_view level_name;   ///< text form of `level`
        std::string_view sink_name;    ///< rendered by %n
        const TimestampFormatter* timestamp = nullptr;  ///< backs %+ and %q
        std::string_view color_start;  ///< empty unless the sink colors its output
        std::string_view color_end;
    };

    /**
     * @brief Append one rendered line to @p out
     *
     * Called on the writer thread only. When the sink colors its output but the
     * pattern has no %^, the whole line is wrapped, matching the built-in layout.
     */
    void format(std::string& out, const LogEntry& entry, const Context& ctx) const;

private:
    enum class Flag : uint8_t {
        // A run of date/time flags and their separators that turned out to be one
        // contiguous slice of the cached "YYYY-MM-DD HH:MM:SS" text, fused by
        // compile() into a single memcpy. literal_off/literal_len index that text
        // rather than literals_. May carry a fraction; see Op::frac_digits.
        kCachedSlice,
        kLiteral, kMessage, kLevel, kLevelShort, kThreadId, kProcessId, kTag, kSinkName,
        kSourceFile, kSourceLine, kSourceLoc,
        kYear4, kYear2, kMonth, kDay, kHour24, kHour12, kAmPm, kMinute, kSecond,
        kMillis, kMicros, kNanos, kTimeHMS, kDateMDY, kDateTimeFull, kEpochSeconds,
        kWeekdayShort, kWeekdayLong, kMonthShort, kMonthLong,
        kColorBegin, kColorEnd, kDefaultHeader, kConfiguredTimestamp
    };

    struct Op {
        Flag flag = Flag::kLiteral;
        bool left_align = false;
        uint8_t width = 0;         // 0 means "natural width"
        // For a kCachedSlice: a one-character separator and 3, 6 or 9 sub-second
        // digits written after the slice, fused from "%S.%e"/"%S.%f"/"%S.%F".
        // frac_digits is 0 when there is no fraction.
        char frac_sep = 0;
        uint8_t frac_digits = 0;
        uint32_t literal_off = 0;  // offset into literals_, for kLiteral
        uint32_t literal_len = 0;
        // The literal run in front of this op, in literals_, written before it
        // (and outside its width) so that it costs no dispatch of its own.
        uint32_t prefix_off = 0;
        uint32_t prefix_len = 0;
    };

    void compile(std::string_view pattern);
    /// Map a flag character to its op. @throws std::invalid_argument if unknown.
    static Flag flag_for(char c, std::string_view pattern);

    /**
     * @brief True if @p flag renders a calendar field, and so reads the cache
     *
     * The one list of the flags that need a broken-down time: compile() asks it
     * what to set needs_cache_ to, and format() hands write_op() a cache only
     * when it says so. %e, %f, %F and %E are the time flags that answer false:
     * they slice or divide the entry's own timestamp and never look at a tm.
     */
    static bool flag_needs_cache(Flag flag) noexcept;

    /**
     * @brief Fuse runs of date/time ops into single kCachedSlice copies
     *
     * "%Y-%m-%d %H:%M:%S" is twelve ops that between them reproduce, character
     * for character, the nineteen bytes cached_second() already holds. Detecting
     * that at compile time turns the commonest timestamp patterns into one
     * memcpy, which is what keeps a spelled-out pattern as cheap as the built-in
     * layout instead of paying a dispatch per field. A slice followed by a
     * one-character literal and %e, %f or %F takes those in as its fraction.
     */
    void fuse_cached_slices();
    /**
     * @brief Fold every literal run into the op after it, as that op's prefix
     *
     * Dispatching an op costs several times the copy a short literal needs, so
     * "[%l] %v" renders as two ops rather than four. A literal that ends the
     * pattern has nothing to fold into and stays an op of its own.
     */
    void fuse_literal_prefixes();
    /// The slice of "YYYY-MM-DD HH:MM:SS" a flag reproduces, if it is exactly one.
    static bool cached_slice_for(Flag flag, size_t& offset, size_t& length) noexcept;
    /// The separator at an index of "YYYY-MM-DD HH:MM:SS", or '\0' at a digit.
    static constexpr char cached_separator_at(size_t index) noexcept {
        switch (index) {
            case 4: case 7:   return '-';
            case 10:          return ' ';
            case 13: case 16: return ':';
            default:          return '\0';
        }
    }
    /// True if @p literal is exactly the cached text starting at @p offset.
    static bool literal_matches_cached(std::string_view literal, size_t offset) noexcept;

    /**
     * @brief Most an op can write that is fixed by the op itself
     *
     * A flag rendering a string the line supplies (the message, the level, the
     * sink name, a source file, a color escape, %+ and %q) counts nothing here;
     * compile() tallies those instead, and line_bound() adds them per line.
     */
    static size_t fixed_length(const Op& op) noexcept;
    /// 3, 6 or 9 for %e, %f and %F; 0 for any other flag.
    static constexpr uint32_t subsecond_digits(Flag flag) noexcept {
        return flag == Flag::kMillis ? 3 : flag == Flag::kMicros ? 6 : flag == Flag::kNanos ? 9 : 0;
    }
    /// An upper bound on one rendered line, which format() sizes the output to.
    size_t line_bound(const LogEntry& entry, const Context& ctx) const noexcept;
    /// Write one op's text. Width padding is applied by the caller.
    void write_op(detail::line_writer& out, const Op& op, const LogEntry& entry,
                  const Context& ctx, const detail::second_cache* cache,
                  uint32_t subsecond_ns) const;

    std::vector<Op> ops_;
    std::string literals_;   // every literal run, concatenated once at compile time
    std::string pattern_;    // kept verbatim for pattern() and diagnostics
    // What line_bound() starts from: the fixed_length() of every op plus every
    // width, which is the most padding a field can take.
    size_t fixed_bound_ = 0;
    // How many ops render each string the line supplies, so line_bound() is a
    // handful of multiply-adds rather than a walk of the ops.
    uint32_t message_count_ = 0;        // %v
    uint32_t level_name_count_ = 0;     // %l
    uint32_t sink_name_count_ = 0;      // %n
    uint32_t source_file_count_ = 0;    // %s %@
    uint32_t color_begin_count_ = 0;    // %^
    uint32_t color_end_count_ = 0;      // %$
    uint32_t timestamp_count_ = 0;      // %q
    uint32_t default_layout_count_ = 0; // %+
    bool has_color_range_ = false;
    // Kept apart because they cost different things. A calendar field needs the
    // per-second localtime() behind cached_second(); %e/%f/%F need one division
    // of the entry's own timestamp. A pattern carrying only sub-second digits
    // pays for neither the lookup nor the cache line it would touch.
    bool needs_cache_ = false;      // %Y %y %m %d %H %I %p %M %S %T %D %c %a %A %b %B
    bool needs_subsecond_ = false;  // %e %f %F
    bool needs_message_ = false;  // skips the std::format pass entirely when false
    // A %^ with no %$ after it. The escape would otherwise stay active past the
    // end of the line and tint everything the terminal prints next.
    bool color_left_open_ = false;
};

namespace detail {

/**
 * @brief Grow-only store of compiled patterns, shared by everything that points into one
 *
 * A compiled pattern reaches the writer thread as a bare pointer, and there is
 * no safe point at which one could be reclaimed (the writer may have loaded it
 * an instant ago), so nothing here is ever freed. The lookup keeps that from
 * becoming a leak: an identical pattern hands back the formatter already held,
 * so a process that toggles between two layouts at runtime (debug detail on and
 * off, say) keeps two formatters rather than one per call. The scan is linear
 * over a handful of entries, on a configuration call.
 *
 * The deque is what makes the pointers safe: it never moves an element it
 * already holds.
 */
class pattern_store {
public:
    /**
     * @brief The formatter for @p pattern, compiling it if this is the first time
     * @return Null for an empty pattern, which means the built-in layout
     * @throws std::invalid_argument on an unknown flag, before anything is stored,
     *         so a bad pattern leaves every caller on the layout it already had
     */
    const PatternFormatter* get(std::string_view pattern) {
        if (pattern.empty()) {
            return nullptr;
        }
        for (const PatternFormatter& owned : owned_) {
            if (owned.pattern() == pattern) {
                return &owned;
            }
        }
        owned_.emplace_back(pattern);
        return &owned_.back();
    }

    /// How many distinct patterns this store has compiled.
    size_t size() const noexcept { return owned_.size(); }

private:
    std::deque<PatternFormatter> owned_;
};

} // namespace detail

class Logger;

class ISink {
public:
    ISink(std::string&& name = "") : name_(std::move(name)) {}
    virtual ~ISink() = default;
    /// Called on the writer thread for every entry routed here. @p entry is the
    /// writer's own copy, not the ring slot, so nothing changes it during the
    /// call; it is reused for the next entry, so keep a copy, not the reference.
    virtual void write(const LogEntry& entry) = 0;
    virtual void flush() = 0;

    void set_min_level(LogLevel level) noexcept { min_level_.store(level, std::memory_order_release); }
    LogLevel min_level() const noexcept { return min_level_.load(std::memory_order_relaxed); }

    /**
     * @brief Fast-path check for the LOG_SINK_* macros
     * @param logger The logger the entry will be handed to
     *
     * True when an entry at this level, targeted at this sink, would actually be
     * written. Checks the sink's own minimum level before consulting the logger,
     * so a filtered-out call never touches its arguments.
     *
     * The index_ test is needed for correctness: an unregistered sink has index
     * -1, and -1 means "broadcast to every sink" further down the pipeline.
     *
     * Callers that go on to log should pass the same Logger reference they will
     * log through, as the macros do. Resolving Logger::instance() separately for
     * the check and the call costs a second atomic load, and lets a set_instance()
     * landing in between test one logger and write to another.
     */
    bool should_log(const Logger& logger, LogLevel level) const noexcept;

    /// Convenience overload resolving Logger::instance() itself.
    bool should_log(LogLevel level) const noexcept;

    /**
     * @brief Set whether this sink is dedicated (logs only its own entries)
     * @param dedicated True to make the sink dedicated, false otherwise
     */
    void set_dedicated(bool dedicated) noexcept { dedicated_ = dedicated; }

    /**
     * @brief Check if this sink is dedicated (logs only its own entries)
     * @return True if the sink is dedicated, false otherwise
     */
    bool is_dedicated() const noexcept { return dedicated_; }

    /**
     * @brief Log a message with a specific log level and format to this sink only
     * @param level LogLevel of the message
     * @param format Format string (printf-style)
     * @param args Arguments for the format string
     */
    template<typename FormatT, typename... Args>
    void log(LogLevel level, FormatT&& format, Args&&... args);

    template<typename FormatT, typename... Args>
    void log_trace(FormatT&& format, Args&&... args);

    template<typename FormatT, typename... Args>
    void log_debug(FormatT&& format, Args&&... args);

    template<typename FormatT, typename... Args>
    void log_info(FormatT&& format, Args&&... args);

    template<typename FormatT, typename... Args>
    void log_warn(FormatT&& format, Args&&... args);

    template<typename FormatT, typename... Args>
    void log_error(FormatT&& format, Args&&... args);

    template<typename FormatT, typename... Args>
    void log_fatal(FormatT&& format, Args&&... args);

    const std::string_view name() const noexcept { return name_; }

    int index() const noexcept { return index_; }
    void set_index(int idx) noexcept { index_ = idx; }

    /**
     * @brief Set this sink's line layout, overriding any logger-wide default
     * @param pattern An spdlog-style pattern, or empty to stop overriding
     * @throws std::invalid_argument if the pattern contains an unknown flag,
     *         in which case the sink keeps the layout it already had
     *
     * Passing an empty pattern removes this sink's override rather than pinning
     * it to the built-in layout: the sink goes back to following
     * Logger::set_pattern(), including any default set later. On a sink with no
     * logger-wide default that is the built-in layout, which is what an
     * unconfigured sink uses anyway.
     *
     * The pattern is compiled here and published to the writer thread with a
     * single release store, so logging never blocks on this and the writer never
     * takes a lock to read it. Marking the sink explicitly patterned also stops a
     * later Logger::set_pattern() from overwriting a deliberate choice.
     *
     * Safe to call while logging is in flight, but not concurrently with itself:
     * it is a configuration call. Each call retains its compiled pattern (a few
     * hundred bytes) for the life of the sink, so a pointer the writer thread has
     * already loaded can never dangle.
     */
    void set_pattern(std::string_view pattern);

    /// The active pattern, or empty when the sink uses the built-in layout.
    std::string_view pattern() const noexcept;

    /// Change the timestamp rendered by the built-in layout, %+ and %q.
    void set_timestamp_format(TimestampFormatter::Format format);
    void set_timestamp_format(const std::string& custom_format);

protected:
    /**
     * @brief The entry's formatted message, and false if it could not be formatted
     * @return A view valid until the next call on this sink or the next entry;
     *         copy it to keep it
     *
     * While the logger dispatches an entry, its message is formatted once and
     * shared by every sink that asks for it, so N text sinks cost one format.
     * Called outside a dispatch (a sink written to directly), it formats into a
     * buffer this sink reuses. Writer thread only.
     */
    std::pair<std::string_view, bool> formatted_message(const LogEntry& entry);

    /// formatted_message() as an owned string, for a caller that keeps it.
    std::pair<std::string, bool> format_log_message(const LogEntry& entry);

    /// Maps a level to the escape sequence that opens its color. Null for a sink
    /// that does not color its output.
    using ColorFn = std::string_view (*)(LogLevel) noexcept;

    /**
     * @brief Render one entry into this sink's reusable buffer
     * @param color_for Resolves the opening escape, or null for no color
     * @param color_end Escape sequence closing it
     * @return A view valid until the next format_log_entry() call on this sink
     *
     * The single implementation of a log line, shared by every text sink. Writer
     * thread only. Reusing the buffer is what keeps a steady-state line free of
     * allocations, so do not hold the view across calls; copy it to keep it.
     *
     * The color is resolved from the level the line actually reports, which is
     * why this takes a function rather than a ready-made escape: an entry whose
     * message will not format is reported at ERROR, and that is only known once
     * the message has been attempted, inside here.
     */
    std::string_view format_log_entry(const LogEntry& entry,
                                      ColorFn color_for = nullptr,
                                      std::string_view color_end = {});

    /// format_log_entry(), appending the line to @p out rather than to this
    /// sink's buffer - for a sink that batches lines, so a line is rendered
    /// where it is going instead of copied there. Writer thread only.
    void append_log_entry(std::string& out, const LogEntry& entry,
                          ColorFn color_for = nullptr, std::string_view color_end = {});

private:
    friend class Logger;
    /**
     * @brief Record a new logger-wide default, already compiled
     * @param store The logger's pattern store, kept alive for as long as this
     *              sink might still render through @p compiled
     * @param compiled The formatter for that default, or null for the built-in layout
     *
     * Takes effect unless this sink has a pattern of its own, but is remembered
     * either way so set_pattern("") can fall back to whatever the default is at
     * that point. The formatter arrives compiled because every sink inheriting
     * the same default shares one, rather than each compiling the same text.
     *
     * It is noexcept because Logger::set_pattern() walks every sink calling
     * this, and a throw partway through would leave the sinks split between two
     * layouts. Nothing here allocates: the formatter is already compiled, and the
     * store arrives as a shared_ptr the caller copied.
     */
    void apply_default_pattern(std::shared_ptr<detail::pattern_store> store,
                               const PatternFormatter* compiled) noexcept;
    /// Publish the layout that currently wins: this sink's own, else the default.
    void publish_active_pattern() noexcept;

protected:
    std::string name_;
    int index_ = -1; // Index assigned by Logger when added
    // Atomic because the LOG_SINK_* macros read it from producer threads while
    // set_min_level() may run concurrently on another. LogLevel is uint8_t-backed,
    // so this stays lock-free.
    std::atomic<LogLevel> min_level_{LogLevel::L_TRACE}; // Minimum level for this sink
    bool dedicated_ = false; // Whether this sink is dedicated (logs only its own entries)
    // Left deliberately default-constructed: TimestampFormatter's own default is
    // Format::WITH_MICROSECONDS, which is the documented default timestamp for
    // every sink. Do not "tidy" this into an explicit initializer.
    TimestampFormatter timestamp_formatter_;
    // Writer thread only; reused across entries so a steady-state line allocates
    // nothing at all.
    std::string format_buffer_;
    // Where formatted_message() formats when no dispatch is sharing one. Writer
    // thread only, reused like format_buffer_.
    std::string message_buffer_;
    // This sink's own patterns, from set_pattern(). Grow-only, so a pointer the
    // writer thread already loaded stays valid even as set_pattern() publishes a
    // replacement.
    detail::pattern_store owned_patterns_;
    // The logger's store, holding whatever inherited_pattern_ points at. Held by
    // shared_ptr rather than trusted to outlive the sink: a caller can keep its
    // own shared_ptr to a sink past Logger::reset(), or past the destruction of a
    // Logger it installed with set_instance().
    std::shared_ptr<detail::pattern_store> inherited_store_;
    // The two layouts that compete, kept apart so the override is reversible:
    // this sink's own wins while it is set, and clearing it falls back to
    // whatever the logger-wide default is by then. Null means "not set".
    const PatternFormatter* explicit_pattern_ = nullptr;
    const PatternFormatter* inherited_pattern_ = nullptr;
    // The winner of those two, which is all the writer thread reads.
    std::atomic<const PatternFormatter*> active_pattern_{nullptr};
};

namespace detail {

// Normalize the many ways a sink is held into a plain pointer, so one macro
// accepts a reference, a raw pointer, or a smart pointer. A pointer (rather
// than a reference) lets the caller null-check an empty smart pointer.
inline ISink* sink_ptr(ISink& sink) noexcept { return &sink; }
inline ISink* sink_ptr(ISink* sink) noexcept { return sink; }
template<typename T>
inline ISink* sink_ptr(const std::shared_ptr<T>& sink) noexcept { return sink.get(); }
template<typename T, typename D>
inline ISink* sink_ptr(const std::unique_ptr<T, D>& sink) noexcept { return sink.get(); }

/**
 * @brief Open @p path into @p stream with an explicit buffer, creating parents first
 *
 * Factored out of FileSinkBase::open_stream() so the statistics CSV writer can
 * reuse it. The statistics thread is not a sink (sinks belong to the writer
 * thread alone), so it cannot reach that protected member, and duplicating the
 * body would leave two copies of the buffering and directory rules to keep in
 * step.
 *
 * Callers check @p stream afterwards and report failures in their own terms.
 * Directory creation is best-effort: if it fails the open fails too, which the
 * caller already handles.
 *
 * @p buffer backs the stream and must outlive it, since pubsetbuf() does not
 * take ownership. It is only installed while the stream is closed, which is the
 * only state in which it takes effect.
 */
/// Size of the explicit stream buffer open_buffered_stream() installs.
inline constexpr size_t kStreamBufferSize = 64 * 1024;

/// What a text-mode stream turns '\n' into here. Text sinks write binary streams
/// and add it themselves, so files come out the same as text mode would make them.
#ifdef _WIN32
inline constexpr std::string_view kLineEnding = "\r\n";
#else
inline constexpr std::string_view kLineEnding = "\n";
#endif

inline void open_buffered_stream(std::ofstream& stream, std::vector<char>& buffer,
                                 const std::filesystem::path& path,
                                 std::ios::openmode mode, size_t buffer_size) {
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec); // no-op when it already exists
    }
    if (buffer.empty()) {
        buffer.resize(buffer_size);
    }
    stream.rdbuf()->pubsetbuf(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    stream.open(path, mode);
}

} // namespace detail

struct RotationConfig {
    size_t max_file_size = 10 * 1024 * 1024; // 10MB
    size_t max_files = 5;
    bool compress_old = false;
    std::chrono::hours rotation_hour = std::chrono::hours(0); // Daily at midnight
};

class ConsoleSink : public ISink {
public:
    explicit ConsoleSink(bool use_colors = true, bool use_stderr_for_errors = true,
                         TimestampFormatter::Format timestamp_format = TimestampFormatter::Format::WITH_MICROSECONDS,
                         std::string&& name = "");
    
    explicit ConsoleSink(const std::string& custom_timestamp_format, bool use_colors = true, 
                        bool use_stderr_for_errors = true, std::string&& name = "");

    void write(const LogEntry& entry) override;
    void flush() override;

private:
    static std::string_view get_color_code(LogLevel level) noexcept;
    static std::string_view get_reset_code() noexcept;

    bool use_colors_;
    bool use_stderr_for_errors_;
};

/**
 * @brief Shared file-stream plumbing for sinks that write to a file
 *
 * Owns the stream, its explicit buffer, the path, and the write cache text
 * sinks batch their lines in (see write_line()). Says nothing about what goes
 * into the file, which is what lets FileSink (text) and BinarySink (raw bytes)
 * share it. A subclass writing file_stream_ directly should call write_cached()
 * first if it also uses write_line(), or its bytes land ahead of cached lines.
 */
class FileSinkBase : public ISink {
public:
    /// Hands whatever is still in the write cache to the file.
    ~FileSinkBase() override;

    std::string file_path() const { return file_path_.string(); }

    /// Hands the write cache to the file, then flushes the stream.
    void flush() override;

    /// Bytes a text sink collects before handing them to the file in one write,
    /// kDefaultWriteCacheSize unless changed. Smaller keeps less unwritten during
    /// a long burst; 0 writes every line as it comes. Set it before the sink is
    /// added to a running logger: the writer thread is what fills the cache.
    void set_write_cache_size(size_t bytes) noexcept { write_cache_size_ = bytes; }
    size_t write_cache_size() const noexcept { return write_cache_size_; }

    /// See set_write_cache_size(). 256 KiB: measured on Windows, 64 KiB made a
    /// line 20-30% slower, and 1 MiB made it 2-13% faster for four times the memory.
    static constexpr size_t kDefaultWriteCacheSize = 256 * 1024;

protected:
    /**
     * @brief Open path, throwing if it cannot be opened
     * @param mode Open mode; binary sinks must include std::ios::binary
     */
    FileSinkBase(const std::filesystem::path& file_path, std::ios::openmode mode, std::string&& name);

    /**
     * @brief Open file_stream_ on path, creating any missing parent directories first.
     *
     * Callers check file_stream_ afterwards to report failures in their own terms.
     * Directory creation is best-effort: if it fails the open fails too, which the
     * caller already handles.
     */
    void open_stream(const std::filesystem::path& path, std::ios::openmode mode);

    /// Hand the write cache to the file, then close the stream. What rotation
    /// calls, so cached lines land in the file they were written for.
    void close_stream();

    /**
     * @brief Render @p entry as a line into the write cache
     * @return The bytes it adds to the file, line ending included
     *
     * The line is formatted straight into the cache and ended with kLineEnding,
     * and the cache goes to the stream in one write once it reaches
     * write_cache_size(). Per line that is a few copies instead of two stream
     * insertions; on MSVC each of those also made the CRT scan the text to turn
     * '\n' into "\r\n", which cost more than formatting the line. So text sinks
     * open their streams binary and translate here, newlines inside a message
     * included, which leaves the file what text mode would have made it.
     */
    size_t write_line(const LogEntry& entry);

    /// Hand everything in the write cache to the stream.
    void write_cached();

    /// Size of the explicit stream buffer installed by open_stream().
    static constexpr size_t kStreamBufferSize = detail::kStreamBufferSize;

    std::filesystem::path file_path_;
    /// Backing store for file_stream_'s buffer. Held by the sink so it outlives
    /// every open/close cycle; pubsetbuf() does not take ownership. Declared before
    /// file_stream_ so it is destroyed after it: ~ofstream flushes from this buffer.
    std::vector<char> stream_buffer_;
    std::ofstream file_stream_;
    /// Lines rendered by write_line() and not yet handed to file_stream_.
    std::string write_cache_;
    size_t write_cache_size_ = kDefaultWriteCacheSize;
};

class FileSink : public FileSinkBase {
public:
    explicit FileSink(const std::filesystem::path& file_path,
                      TimestampFormatter::Format timestamp_format = TimestampFormatter::Format::WITH_MICROSECONDS,
                      std::string&& name = "");

    explicit FileSink(const std::filesystem::path& file_path, const std::string& custom_timestamp_format, std::string&& name = "");

    void write(const LogEntry& entry) override;

protected:
    /// Binary, because write_line() writes the platform line ending itself.
    static constexpr std::ios::openmode kAppendMode = std::ios::binary | std::ios::app;
    /// What a rotation opens its new file with.
    static constexpr std::ios::openmode kTruncateMode = std::ios::binary | std::ios::out | std::ios::trunc;
};

class RotatingFileSink : public FileSink {
public:
    RotatingFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                    TimestampFormatter::Format timestamp_format = TimestampFormatter::Format::WITH_MICROSECONDS,
                    std::string&& name = "");
    
    RotatingFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                    const std::string& custom_timestamp_format, std::string&& name = "");
    
    void write(const LogEntry& entry) override;

private:
    void check_rotation();
    void rotate_files();
    
    RotationConfig config_;
    std::filesystem::path base_path_;
    size_t current_file_size_;
};

class DailyFileSink : public FileSink {
public:
    DailyFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                 TimestampFormatter::Format timestamp_format = TimestampFormatter::Format::WITH_MICROSECONDS,
                 std::string&& name = "");

    DailyFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                 const std::string& custom_timestamp_format, std::string&& name = "");

    void write(const LogEntry& entry) override;

protected:
    void check_rotation();
    virtual std::string get_date_string() const;
    void rotate_daily_files();
    void rotate_files_for_date(const std::string& date);

    std::filesystem::path get_daily_filename() const;
    std::filesystem::path get_dated_filename(const std::string& date) const;
    std::filesystem::path get_dated_indexed_filename(const std::string& date, size_t index) const;

    RotationConfig config_;
    std::filesystem::path base_path_;
    std::string current_date_;
    size_t current_file_size_;
};

/**
 * @brief Writes raw binary payloads to a file, byte for byte
 *
 * Every BinaryView argument of an entry is written out verbatim, in the order it
 * was logged. Nothing else about the entry reaches the file: no timestamp,
 * level, format string, separators or framing. The file is exactly the
 * concatenation of what the caller encoded, so the encoding (and any framing
 * needed to read it back) is entirely the caller's to define.
 *
 * @code
 * auto capture = Logger::instance().add_binary_sink("md.bin", "capture");
 * LOG_SINK_INFO(capture, "{}", slick::logger::as_binary(&msg, sizeof(msg)));
 * @endcode
 *
 * Entries carrying no binary argument produce no output. The sink is dedicated
 * by default so broadcast text entries, which it could not write anyway, never
 * reach it; call set_dedicated(false) to also receive them.
 *
 * Payloads are capped at kMaxPayloadBytes (see as_binary). Split larger records
 * across several calls.
 */
class BinarySink : public FileSinkBase {
public:
    explicit BinarySink(const std::filesystem::path& file_path, std::string&& name = "");

    void write(const LogEntry& entry) override;

    /// Bytes this sink has written since it was constructed.
    /// Safe to poll from any thread while logging is in flight.
    size_t bytes_written() const noexcept { return bytes_written_.load(std::memory_order_relaxed); }

protected:
    /**
     * @brief Write one payload to the stream
     *
     * The extension point for framing: override to prefix a length, a header, or
     * a record index. Called once per binary argument, on the writer thread only.
     */
    virtual void write_payload(const std::byte* data, size_t size);

    // Written on the writer thread, but bytes_written() is public and callers
    // poll it while logging is in flight. Relaxed throughout: it is a progress
    // counter that orders nothing else.
    std::atomic<size_t> bytes_written_{0};
};

namespace detail {

// EncodedFileSink's file: records, each a kind byte then its fields, unaligned,
// in the writer's byte order (the reader checks the header's 0x01020304).
//   'H' "SLICKLOG" u16 version, u16 0, u32 0x01020304 - starts every session
//   'T' u32 id, u32 size, bytes - a format string or file name; ids count from 1
//   'E' u8 level, u8 bits, u8 arg_count, u64 timestamp, u32 thread_id, u32 format,
//       [u32 file, u32 line], [u32 pid, u8 tag size, tag], then per argument
//       u8 ArgType and its value: 1, 2, 4 or 8 bytes (a wchar_t as 4, a pointer
//       as 8), or u32 size and bytes for a string or BLOB.
// A text id of 0 means the text follows inline, as u32 size and bytes.
inline constexpr char kEncodedMagic[8] = {'S', 'L', 'I', 'C', 'K', 'L', 'O', 'G'};
inline constexpr uint16_t kEncodedVersion = 1;
inline constexpr uint32_t kEncodedByteOrder = 0x01020304;
inline constexpr char kEncodedHeader = 'H';
inline constexpr char kEncodedText = 'T';
inline constexpr char kEncodedEntry = 'E';
inline constexpr uint8_t kEncodedLocated = 0x01;  // file and line follow
inline constexpr uint8_t kEncodedProcess = 0x02;  // pid and tag follow
inline constexpr size_t kEncodedHeaderSize = 1 + sizeof(kEncodedMagic) + 2 + 2 + 4;

/// Bytes an argument takes in an encoded entry by ArgType, or 0 for one written
/// another way: a wchar_t (as 4 bytes everywhere), a pointer not 8 bytes wide
/// (as 8), and the strings and BLOB (a u32 size, then the bytes). At namespace
/// scope: a local constexpr array can be rebuilt on the stack on every call.
inline constexpr uint8_t kEncodedArgBytes[] = {1, 1, 1, 0, 1, 2, 4, 8, 1, 2, 4, 8, 4, 8,
                                               sizeof(void*) == 8 ? 8 : 0, 0, 0, 0};
static_assert(sizeof(kEncodedArgBytes) == static_cast<size_t>(ArgType::BLOB) + 1, "a new ArgType needs its size here");

inline uint8_t encoded_arg_bytes(ArgType type) noexcept {
    const auto index = static_cast<size_t>(type);
    return index < sizeof(kEncodedArgBytes) ? kEncodedArgBytes[index] : 0;
}

/**
 * @brief Format strings and file names already in an encoded file, by id
 *
 * Looked up by address first: a literal stays at one address, so a steady-state
 * entry costs one direct-mapped slot and a compare against the stored copy. The
 * compare is what stops an address reused for other text (a ring slot, a
 * reloaded plugin) from taking the old id. A miss is looked up by content, which
 * is how copied text (a runtime format, a collector's entries) shares an id.
 * Writer thread only.
 */
class text_table {
public:
    static constexpr size_t kDefaultLimit = size_t{16} << 20;

    text_table() : hints_(std::make_unique<hint[]>(kHints)) {}

    /// The id of @p text, adding it when new (@p added set), or 0 when the table
    /// is full and the text must go inline.
    SLICK_LOGGER_FORCE_INLINE uint32_t intern(std::string_view text, bool& added) {
        hint& h = hints_[hint_index(text.data())];
        if (h.ptr == text.data() && h.size == text.size() && same(h.copy, text)) [[likely]] {
            added = false;
            return h.id;
        }
        return intern_slow(text.data(), text.size(), h, added);
    }

    /// Bytes the table may hold, counting a fixed overhead per text.
    void set_limit(size_t bytes) noexcept { limit_ = bytes; }

    /// Drop every text, so a new file can define them again from id 1.
    void clear() noexcept {
        std::fill_n(hints_.get(), kHints, hint{});
        slots_.clear();
        blocks_.clear();
        block_at_ = nullptr;
        block_left_ = 0;
        count_ = 0;
        used_ = 0;
        next_id_ = 1;
    }

private:
    struct hint {
        const char* ptr = nullptr;  // where the text was last seen
        const char* copy = nullptr; // its bytes, kept here
        uint32_t size = 0;
        uint32_t id = 0;
    };
    struct slot {
        uint64_t hash = 0;
        const char* copy = nullptr;
        uint32_t size = 0;
        uint32_t id = 0; // 0: empty
    };
    static constexpr size_t kHints = 1024;            // power of two
    static constexpr size_t kOverheadPerText = 64;   // a slot, a hint, the table's slack
    static constexpr size_t kBlockSize = 64 * 1024;

    static size_t hint_index(const char* ptr) noexcept {
        // Fibonacci hashing, as message_formats: literals sit at small aligned strides.
        return static_cast<size_t>((static_cast<uint64_t>(reinterpret_cast<uintptr_t>(ptr)) *
                                    0x9E3779B97F4A7C15ull) >> 54);
    }
    static uint64_t hash(std::string_view text) noexcept;
    static uint64_t load8(const char* p) noexcept {
        uint64_t word;
        std::memcpy(&word, p, 8);
        return word;
    }
    static uint32_t load4(const char* p) noexcept {
        uint32_t word;
        std::memcpy(&word, p, 4);
        return word;
    }
    /// Whether @p text matches @p copy. Overlapping words XORed together, one
    /// branch at the end: the early exits of a memcmp-style loop cost an entry
    /// more than the compare itself.
    static SLICK_LOGGER_FORCE_INLINE bool same(const char* copy, std::string_view text) noexcept {
        const char* const b = text.data();
        const size_t n = text.size();
        if (n >= 8) {
            uint64_t diff = load8(copy + n - 8) ^ load8(b + n - 8);
            for (size_t i = 0; i + 8 < n; i += 8) {
                diff |= load8(copy + i) ^ load8(b + i);
            }
            return diff == 0;
        }
        if (n >= 4) {
            return ((load4(copy) ^ load4(b)) | (load4(copy + n - 4) ^ load4(b + n - 4))) == 0;
        }
        for (size_t i = 0; i < n; ++i) {
            if (copy[i] != b[i]) {
                return false;
            }
        }
        return true;
    }
    /// Pointer and size rather than a string_view, which the Windows x64 ABI
    /// passes through memory: the hot caller would spill it on every entry.
    uint32_t intern_slow(const char* data, size_t size, hint& h, bool& added);
    void insert(const slot& s) noexcept;
    /// Keep a copy of @p text. Blocks never move, so a copy keeps its address.
    const char* store(std::string_view text);

    std::unique_ptr<hint[]> hints_;
    std::vector<slot> slots_;  // open addressing, at most half full
    std::vector<std::unique_ptr<char[]>> blocks_; // every text, so a hit is checked against its bytes
    char* block_at_ = nullptr;
    size_t block_left_ = 0;
    size_t count_ = 0;
    size_t used_ = 0;          // text bytes plus kOverheadPerText per text
    size_t limit_ = kDefaultLimit;
    uint32_t next_id_ = 1;
};

} // namespace detail

/**
 * @brief Writes entries in binary, for EncodedLogReader or slick_log_decode to render later
 *
 * A text sink formats every entry on the writer thread, hundreds of nanoseconds
 * a line. This one writes what the entry holds: timestamp, level, thread, source
 * location and each argument as its bytes, with a format string or file name
 * written once and referred to by id after that. The writer drains entries with
 * arguments 3-6x faster than through FileSink, into a smaller file.
 *
 * Read it back with EncodedLogReader, or render it with the slick_log_decode
 * tool, which writes exactly what a FileSink would have. Each sink starts its
 * session with a header, so appending to an existing file is fine. Not rotated.
 *
 * @code
 * Logger::instance().add_encoded_file_sink("app.slog");
 * // later: slick_log_decode app.slog -o app.log
 * @endcode
 */
class EncodedFileSink : public FileSinkBase {
public:
    explicit EncodedFileSink(const std::filesystem::path& file_path, std::string&& name = "");
    /// Hands whatever is still buffered to the file.
    ~EncodedFileSink() override;

    void write(const LogEntry& entry) override;
    void flush() override;

    /// Most bytes of format strings and file names kept to refer to by id
    /// (16 MiB by default). Past it, new text goes inline in every entry using it.
    /// Set before logging: the writer thread reads it.
    void set_text_table_limit(size_t bytes) noexcept { texts_.set_limit(bytes); }

protected:
    /// Bytes in the current file, written or still buffered.
    size_t file_size() const noexcept { return file_bytes_ + used_; }

    /**
     * @brief Close the current file, let @p retire move it aside, then start a new one
     *
     * The new file, at the same path, starts with a header and defines each text
     * again as entries use it, so every file decodes on its own. Call it only
     * between entries, since an entry refers to texts defined in its own file.
     */
    template<typename Retire>
    void restart_file(Retire&& retire) {
        drain();
        close_stream();
        retire();
        open_stream(file_path_, std::ios::binary | std::ios::out | std::ios::trunc);
        file_bytes_ = 0;
        texts_.clear();
        write_header();
    }

private:
    void write_header();
    /// The id of @p text, writing its definition first when new, or 0 to inline it.
    SLICK_LOGGER_FORCE_INLINE uint32_t text_id(std::string_view text) {
        bool added = false;
        const uint32_t id = texts_.intern(text, added);
        if (added) [[unlikely]] {
            write_text(id, text.data(), text.size());
        }
        return id;
    }
    /// A text's definition record. Out of line, so the rare path stays out of
    /// write(), and pointer and size for the reason intern_slow() takes them.
    void write_text(uint32_t id, const char* data, size_t size);
    /// Room for @p size more bytes at the end of the buffer.
    SLICK_LOGGER_FORCE_INLINE char* reserve(size_t size) {
        if (used_ + size > buffer_.size()) [[unlikely]] {
            grow(size);
        }
        return buffer_.data() + used_;
    }
    void grow(size_t size);
    /// Hand the buffer to the stream. Out of line: once per write_cache_size() bytes.
    void drain();

    detail::text_table texts_;
    // Records are written through a pointer into this buffer, which goes to the
    // file once it holds write_cache_size() bytes. Growing a std::string per
    // record, as text sinks do, cost a third of the time an entry takes here.
    std::vector<char> buffer_;
    size_t used_ = 0;
    size_t file_bytes_ = 0; // bytes already written to the current file
};

/**
 * @brief EncodedFileSink that rotates by size, with RotatingFileSink's file names
 *
 * When app.slog reaches RotationConfig::max_file_size it moves to app_1.slog and
 * older files shift to _2 and up, keeping max_files. Each file starts with a
 * header and defines the texts it uses, so each decodes on its own. Decode several
 * oldest first: slick_log_decode app_2.slog app_1.slog app.slog.
 */
class RotatingEncodedFileSink : public EncodedFileSink {
public:
    RotatingEncodedFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                            std::string&& name = "");

    void write(const LogEntry& entry) override;

private:
    RotationConfig config_;
};

/**
 * @brief EncodedFileSink that rotates by date, with DailyFileSink's file names
 *
 * app.slog holds the current date's entries. When an entry's timestamp reaches
 * local midnight, the file moves to app_YYYY-MM-DD.slog, so every entry lands in
 * its own date's file. If RotationConfig::max_file_size is set it also rotates
 * within a date, to app_YYYY-MM-DD_001.slog and up, keeping max_files per date.
 * On open, the sink moves aside a file left from an earlier date.
 */
class DailyEncodedFileSink : public EncodedFileSink {
public:
    DailyEncodedFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                         std::string&& name = "");

    void write(const LogEntry& entry) override;

private:
    /// Make the date of @p timestamp (ns since epoch) the current one.
    void start_date(uint64_t timestamp);
    void rotate(uint64_t timestamp);

    RotationConfig config_;
    std::string date_;      // the current file's date
    uint64_t next_day_ = 0; // start of the next date in ns since epoch, checked against each entry
};

/**
 * @brief Reads a file written by EncodedFileSink back as LogEntry values
 *
 * Each entry comes back as the sink saw it, so a sink renders it exactly as it
 * would have then: give them to a FileSink to get the text file back.
 *
 * @code
 * EncodedLogReader reader("app.slog");
 * FileSink text("app.log");
 * while (const LogEntry* entry = reader.next()) text.write(*entry);
 * if (!reader.error().empty()) std::cerr << reader.error() << '\n';
 * @endcode
 */
class EncodedLogReader {
public:
    /// @throws std::runtime_error if @p path cannot be opened, or holds
    ///         something other than an EncodedFileSink file this version reads
    explicit EncodedLogReader(const std::filesystem::path& path);

    /// The next entry, valid until the next call, or null at the end of the file
    /// or at a record it cannot read (see error()).
    const LogEntry* next();

    /// Why reading stopped before the end of the file, such as a record cut
    /// short by a crash. Empty when it read everything.
    const std::string& error() const noexcept { return error_; }

private:
    /// At least @p size unread bytes in the buffer, false at the end of the file.
    bool fill(size_t size);
    template<typename T>
    bool read(T& value);
    /// A u32 size and that many bytes, appended to @p out.
    bool read_text(std::string& out);
    /// Read a header record, its kind byte already read.
    bool read_header();
    bool read_definition();
    bool read_entry();
    /// Stop at a bad record: keep @p why for error(), return false.
    bool fail(std::string why);

    std::ifstream file_;
    std::vector<char> buffer_;
    size_t pos_ = 0;
    size_t end_ = 0;
    uint64_t consumed_ = 0;         // file offset of buffer_[pos_]
    // By id - 1. A deque, so a text keeps its address as more arrive: entries
    // point at it, and the format cache keys on that address.
    std::deque<std::string> texts_;
    std::string strings_;           // this entry's inline texts and arguments
    LogEntry entry_{};
    std::string error_;
};

/**
 * @brief One sample of the logging pipeline, published by the statistics thread
 *
 * Most fields are derived from counters that already exist (the two ring write
 * cursors, the writer thread's read cursor and slick-queue's loss counter), so
 * the producer path is untouched and logging costs the same whether statistics
 * are enabled or not.
 *
 * The string occupancy fields are a small exception: with statistics enabled
 * the writer reads the two ring cursors once per drained batch, not per entry,
 * and compares one of them against its own read cursor. It never looks inside
 * an entry to do it. That is all enabling statistics adds to the logging
 * pipeline, and none of it lands on the producing thread.
 *
 * Read it with Logger::stats_snapshot(). A zeroed instance is what a logger with
 * statistics disabled returns.
 */
struct LogStats {
    // ---- Sample identity ----

    /// Time of the sample, in nanoseconds since the epoch. Read from the logger's
    /// timestamper (system_clock by default), the same clock as
    /// LogEntry::timestamp, so it lines up with the log itself.
    uint64_t timestamp_ns = 0;
    /// Measured seconds since the previous sample; 0.0 on the first one. Rates
    /// below divide by this rather than by the configured interval, so a late
    /// wake-up on a loaded machine does not distort them.
    double interval_sec = 0.0;
    /// How many oversampling ticks fed the _max and _mean figures below. Exposes
    /// the fidelity behind them: a low count means the peak may have been missed.
    uint32_t sample_count = 0;

    // ---- Log entry ring ----

    /// Cumulative entries reserved by producers.
    uint64_t entries_produced = 0;
    /// Cumulative entries claimed by the writer thread. Always 0 in
    /// QueueMode::SharedProducer, which has no writer thread of its own.
    uint64_t entries_consumed = 0;
    /// produced - consumed at report time: how far the reader is behind.
    uint64_t entry_queue_depth = 0;
    /// Peak depth across the reporting interval. This is the figure to alert on:
    /// entry_queue_depth is a single point sample and will miss a burst that
    /// filled the ring and drained again between two reports.
    uint64_t entry_queue_depth_max = 0;
    /// Mean depth across the reporting interval.
    double entry_queue_depth_mean = 0.0;
    uint32_t entry_queue_capacity = 0;
    /// entry_queue_depth as a percentage of capacity, clamped to 100.
    double entry_queue_pct = 0.0;
    /// entry_queue_depth_max as a percentage of capacity, clamped to 100.
    double entry_queue_pct_max = 0.0;
    /// Messages per second entering the queue: the log throughput figure.
    double produced_per_sec = 0.0;
    /// Messages per second leaving it. Steady state has the two roughly equal;
    /// consumed lagging produced is what makes the depth grow.
    double consumed_per_sec = 0.0;

    // ---- String ring: occupancy ----

    /// Bytes between the oldest string the writer thread still needs and the
    /// producers' write cursor, which is the in-flight span of the string ring.
    ///
    /// The logger never calls read() on the string ring, so there is no read
    /// cursor to subtract. Computed instead as write_cursor - frontier, where the
    /// frontier is the position the writer publishes once it has provably drained
    /// past every string below it (see stats_string_frontier_ for the cursor-pair
    /// rule behind that). Entry contents are never read to derive it. Only
    /// meaningful when string_pct_valid. Like string_bytes_written, it measures
    /// ring footprint, including each string's rounding to string_items_per_slot.
    uint64_t string_inflight_bytes = 0;
    /// Peak in-flight span across the reporting interval. Like
    /// entry_queue_depth_max, this is the figure to alert on: a burst that backs
    /// the string ring up and drains again between two reports is invisible to
    /// string_inflight_bytes, which is a single point sample.
    uint64_t string_inflight_bytes_max = 0;
    uint32_t string_buffer_capacity = 0;
    /// string_inflight_bytes as a percentage of capacity, clamped to 100.
    double string_pct = 0.0;
    /// string_inflight_bytes_max as a percentage of capacity, clamped to 100.
    double string_pct_max = 0.0;
    /// False only when there is no string ring to measure at all, because the
    /// logger is not running or was built with a zero-capacity ring. Then
    /// string_inflight_bytes and string_pct carry the previous sample's values
    /// rather than a misleading zero. Whenever a ring exists a measurement is
    /// always available: the frontier is seeded at start(), so there is always a
    /// floor to measure from, and a fully drained queue reports a valid zero.
    bool string_pct_valid = false;

    // ---- String ring: write-cursor rates ----

    /// Cumulative bytes reserved in the string ring. Counts ring footprint, so each
    /// string is included rounded up to LogConfig::string_items_per_slot.
    uint64_t string_bytes_written = 0;
    double string_bytes_per_sec = 0.0;
    /// Bytes written this interval as a percentage of capacity: how much of the
    /// ring was recycled. This is a rate, not an occupancy: 100 means the ring
    /// turned over exactly once during the interval. string_pct is the occupancy.
    double string_turnover_pct = 0.0;
    /// The same figure expressed as whole ring wraps per second.
    double string_wraps_per_sec = 0.0;

    // ---- Loss ----

    /// Entries a producer overwrote before the writer thread could read them, or
    /// while it was copying one out (it then discards the copy).
    /// Always 0 unless the build defines SLICK_LOGGER_ENABLE_LOSS_DETECTION=1,
    /// which kLossDetectionEnabled reports. Counted by the process that reads the
    /// queue, so a SharedProducer reads 0 here; its collector has the count.
    uint64_t entry_loss_count = 0;
    /// Structurally always 0: slick-queue counts losses inside read(), and the
    /// logger never calls read() on the string ring, since strings are reached by
    /// pointer. Present so the CSV schema stays symmetric and self-describing.
    uint64_t string_loss_count = 0;

    // ---- Thread rings (LogConfig::thread_rings) ----

    /// Rings allocated this run, at most max_thread_rings. An exited thread hands
    /// its ring on, so this follows the peak number of logging threads, not every
    /// thread that ever logged. 0 with thread rings off.
    uint32_t thread_ring_count = 0;
};

/**
 * @brief Source of the time stamped on every log entry
 *
 * now() returns nanoseconds since the Unix epoch, which is what
 * LogEntry::timestamp holds and what TimestampFormatter and the pattern flags
 * render as a wall-clock time. A timestamper on another epoch still works, but
 * its entries then render as times counted from 1970.
 *
 * It is called on every logging thread at once, and on the statistics thread,
 * so it must be thread-safe, and it sits on the logging hot path, so it should
 * be cheap. Derive from it for a stateful clock (a calibrated TSC, a simulated
 * clock in a backtest), or pass a lambda or a chrono clock type straight to
 * Logger::set_timestamper() without writing a class at all.
 */
class ITimestamper {
public:
    virtual ~ITimestamper() = default;
    /// The current time, in nanoseconds since the Unix epoch.
    virtual uint64_t now() noexcept = 0;
};

namespace detail {

/// Nanoseconds since @p Clock's epoch. With std::chrono::system_clock this is
/// the logger's default timestamp.
template<typename Clock>
inline uint64_t clock_timestamp() noexcept {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        Clock::now().time_since_epoch()).count());
}

/// Adapts any callable (a lambda with captures, a function, a function pointer)
/// to ITimestamper. now() is noexcept, so a callable that throws terminates.
template<typename F>
class callable_timestamper final : public ITimestamper {
public:
    explicit callable_timestamper(F f) : f_(std::move(f)) {}
    uint64_t now() noexcept override { return static_cast<uint64_t>(f_()); }

private:
    F f_;
};

/// The CPU's free-running counter: the TSC on x86-64, the generic timer's virtual
/// count on ARM64, and 0 where there is neither.
inline uint64_t read_cycle_counter() noexcept {
#if defined(_MSC_VER) && defined(_M_X64)
    return __rdtsc();
#elif defined(_MSC_VER) && defined(_M_ARM64)
    return static_cast<uint64_t>(_ReadStatusReg(0x5F02)); // CNTVCT_EL0, as winnt.h encodes it
#elif defined(__x86_64__)
    return __rdtsc();
#elif defined(__aarch64__)
    uint64_t ticks;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(ticks));
    return ticks;
#else
    return 0;
#endif
}

/// A spin-wait hint to the CPU.
inline void cpu_pause() noexcept {
#if defined(_MSC_VER) && defined(_M_X64)
    _mm_pause();
#elif defined(_MSC_VER) && defined(_M_ARM64)
    __yield();
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
    __asm__ __volatile__("yield" ::: "memory");
#else
    std::this_thread::yield();
#endif
}

/// Whether read_cycle_counter() ticks at one constant rate on every core, so it
/// can stand in for a clock. x86 says so with the invariant-TSC CPUID bit, which
/// hypervisors clear when they cannot keep the promise; ARMv8 requires it.
inline bool cycle_counter_is_steady() noexcept {
#if defined(_MSC_VER) && defined(_M_X64)
    int regs[4];
    __cpuid(regs, static_cast<int>(0x80000000u));
    if (static_cast<unsigned>(regs[0]) < 0x80000007u) {
        return false;
    }
    __cpuid(regs, static_cast<int>(0x80000007u));
    return (regs[3] >> 8) & 1;
#elif defined(__x86_64__)
    unsigned eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0x80000000u, &eax, &ebx, &ecx, &edx) || eax < 0x80000007u) {
        return false;
    }
    __get_cpuid(0x80000007u, &eax, &ebx, &ecx, &edx);
    return (edx >> 8) & 1;
#elif defined(_M_ARM64) || defined(__aarch64__)
    return true;
#else
    return false;
#endif
}

/// (a * b) >> 32 over the full 128-bit product, so neither operand has to be
/// small: a counter delta after an idle hour times a 32.32 rate overflows 64 bits.
inline uint64_t mul_shift_32(uint64_t a, uint64_t b) noexcept {
#if defined(__SIZEOF_INT128__)
    return static_cast<uint64_t>((static_cast<uint128_t>(a) * b) >> 32);
#elif defined(_MSC_VER) && defined(_M_X64)
    uint64_t high;
    const uint64_t low = _umul128(a, b, &high);
    return (high << 32) | (low >> 32);
#elif defined(_MSC_VER) && defined(_M_ARM64)
    return (__umulh(a, b) << 32) | ((a * b) >> 32);
#else
    const uint64_t a_hi = a >> 32, a_lo = a & 0xFFFFFFFFu, b_hi = b >> 32, b_lo = b & 0xFFFFFFFFu;
    const uint64_t mid = a_lo * b_hi + ((a_lo * b_lo) >> 32); // cannot overflow
    return (a_hi * b_hi << 32) + a_hi * b_lo + mid;
#endif
}

} // namespace detail

/**
 * @brief Nanosecond timestamps from the CPU's cycle counter
 *
 * system_clock::now() asks the OS for the time on every log call. This
 * timestamper reads the CPU's time stamp counter instead and converts ticks to
 * nanoseconds since the Unix epoch with one multiply, so entries keep full
 * nanosecond resolution (the counter ticks faster than that on x86-64). On the
 * Windows laptop it was measured on, now() took 25 ns against system_clock's
 * 58 ns, which took 29 ns off a four-argument LOG_INFO.
 *
 * It is anchored to system_clock: the constructor measures the counter's rate
 * against steady_clock over @p calibration (a sleep, so construct it before the
 * hot path starts), and every @p resync_interval the first caller past it
 * re-anchors, refining the rate over everything measured since construction.
 * Drift that has built up is slewed away over the next interval rather than
 * stepped, so timestamps from one thread never go backwards; only a jump in the
 * wall clock larger than a slew can absorb (more than 0.1% of the interval) is
 * followed by a step, as system_clock itself would show it. Readers never wait
 * on a re-anchor in progress.
 *
 * Both @p calibration and @p resync_interval are at least 1 ms. A shorter one,
 * 0 or negative included, is raised to 1 ms. Without that floor on
 * resync_interval, every now() would pay for a re-anchor, which takes two clock reads.
 *
 * Where the counter cannot stand in for a clock (x86 without an invariant TSC,
 * as some virtual machines report, or an architecture with no counter),
 * uses_cycle_counter() is false and now() is simply system_clock. The counter
 * must also agree across cores, which it does on current x86 and ARM systems.
 * On ARM64 its rate is fixed by the platform and can be much coarser: 24 MHz on
 * Apple silicon, so ~42 ns steps there.
 *
 * @code
 * Logger::instance().set_timestamper(std::make_shared<slick::logger::TscTimestamper>());
 * @endcode
 */
class TscTimestamper final : public ITimestamper {
public:
    explicit TscTimestamper(std::chrono::nanoseconds calibration = std::chrono::milliseconds(10),
                            std::chrono::nanoseconds resync_interval = std::chrono::seconds(1));

    uint64_t now() noexcept override;

    /// False when this CPU has no counter that can stand in for a clock, in which
    /// case now() returns system_clock's time instead.
    bool uses_cycle_counter() const noexcept { return use_counter_; }

    /// How often now() re-anchors: resync_interval, raised to 1 ms if shorter.
    std::chrono::nanoseconds resync_interval() const noexcept {
        return std::chrono::nanoseconds(static_cast<int64_t>(resync_interval_ns_));
    }

private:
    /// Floor for calibration and resync_interval (see the class comment).
    static constexpr std::chrono::nanoseconds kMinInterval = std::chrono::milliseconds(1);

    /// One mapping from counter ticks to wall time: ns + (t - ticks) * rate.
    struct Anchor {
        std::atomic<uint64_t> ticks{0};
        std::atomic<uint64_t> ns{0};
        std::atomic<uint64_t> ns_per_tick_q32{0}; ///< nanoseconds per tick, 32.32 fixed point
    };

    /// A counter reading and a clock reading taken as close together as three
    /// attempts allow, the counter value being the midpoint around the clock read.
    template<typename Clock>
    static void sample(uint64_t& ticks, uint64_t& clock_ns) noexcept;

    static uint64_t project(uint64_t ticks, uint64_t anchor_ticks, uint64_t anchor_ns, uint64_t rate) noexcept;

    /// Re-anchor to system_clock, unless another thread already is. Returns
    /// whether this call published a new anchor.
    bool resync() noexcept;

    // Read by every now(): the published anchor pair and what selects between them.
    // A re-anchor writes the anchor not in use and then bumps generation_, so a
    // reader only ever retries, never waits.
    alignas(64) std::atomic<uint64_t> generation_{0};
    Anchor anchors_[2];
    uint64_t resync_ticks_ = 0;
    bool use_counter_ = false;

    // Re-anchor state: touched only by the thread holding resyncing_.
    alignas(64) std::atomic<bool> resyncing_{false};
    uint64_t resync_interval_ns_ = 0;
    uint64_t base_ticks_ = 0;      ///< where the rate is measured from
    uint64_t base_steady_ns_ = 0;
    uint64_t rate_q32_ = 0;        ///< the measured rate, before any slew
};

inline TscTimestamper::TscTimestamper(std::chrono::nanoseconds calibration,
                                      std::chrono::nanoseconds resync_interval)
    : resync_interval_ns_(static_cast<uint64_t>(std::max(resync_interval, kMinInterval).count())) {
    if (!detail::cycle_counter_is_steady()) {
        return;
    }
    sample<std::chrono::steady_clock>(base_ticks_, base_steady_ns_);
    std::this_thread::sleep_for(std::max(calibration, kMinInterval));
    uint64_t ticks = 0, steady_ns = 0;
    sample<std::chrono::steady_clock>(ticks, steady_ns);
    if (ticks <= base_ticks_ || steady_ns <= base_steady_ns_) {
        return; // a counter that did not advance is no clock
    }
    rate_q32_ = static_cast<uint64_t>(static_cast<double>(steady_ns - base_steady_ns_) * 4294967296.0 /
                                      static_cast<double>(ticks - base_ticks_));
    resync_ticks_ = static_cast<uint64_t>(static_cast<double>(resync_interval_ns_) * 4294967296.0 /
                                          static_cast<double>(std::max<uint64_t>(rate_q32_, 1)));

    uint64_t wall_ns = 0;
    sample<std::chrono::system_clock>(ticks, wall_ns);
    anchors_[0].ticks.store(ticks, std::memory_order_relaxed);
    anchors_[0].ns.store(wall_ns, std::memory_order_relaxed);
    anchors_[0].ns_per_tick_q32.store(rate_q32_, std::memory_order_relaxed);
    use_counter_ = rate_q32_ != 0 && resync_ticks_ != 0;
}

template<typename Clock>
inline void TscTimestamper::sample(uint64_t& ticks, uint64_t& clock_ns) noexcept {
    uint64_t best_width = UINT64_MAX;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const uint64_t before = detail::read_cycle_counter();
        const uint64_t ns = detail::clock_timestamp<Clock>();
        const uint64_t width = detail::read_cycle_counter() - before;
        if (width < best_width) {
            best_width = width;
            ticks = before + width / 2;
            clock_ns = ns;
        }
    }
}

inline uint64_t TscTimestamper::project(uint64_t ticks, uint64_t anchor_ticks, uint64_t anchor_ns,
                                        uint64_t rate) noexcept {
    // A thread that read the counter just before another re-anchored can land a
    // few ticks before the new anchor.
    return ticks >= anchor_ticks ? anchor_ns + detail::mul_shift_32(ticks - anchor_ticks, rate)
                                 : anchor_ns - detail::mul_shift_32(anchor_ticks - ticks, rate);
}

inline uint64_t TscTimestamper::now() noexcept {
    if (!use_counter_) [[unlikely]] {
        return detail::clock_timestamp<std::chrono::system_clock>();
    }
    const uint64_t ticks = detail::read_cycle_counter();
    for (;;) {
        const uint64_t generation = generation_.load(std::memory_order_acquire);
        const Anchor& anchor = anchors_[generation & 1];
        const uint64_t anchor_ticks = anchor.ticks.load(std::memory_order_relaxed);
        const uint64_t anchor_ns = anchor.ns.load(std::memory_order_relaxed);
        const uint64_t rate = anchor.ns_per_tick_q32.load(std::memory_order_relaxed);
        // Pairs with the release fence in resync(): if any of the three loads saw
        // a later re-anchor's write, the generation has moved on and this retries.
        std::atomic_thread_fence(std::memory_order_acquire);
        if (generation_.load(std::memory_order_relaxed) != generation) [[unlikely]] {
            continue;
        }
        if (ticks - anchor_ticks >= resync_ticks_ && ticks > anchor_ticks) [[unlikely]] {
            if (resync()) {
                continue; // stamp with the anchor just published
            }
        }
        return project(ticks, anchor_ticks, anchor_ns, rate);
    }
}

inline bool TscTimestamper::resync() noexcept {
    if (resyncing_.load(std::memory_order_relaxed) ||
        resyncing_.exchange(true, std::memory_order_acquire)) {
        return false;
    }
    // Every store below goes to the anchor no reader was handed by the current
    // generation. Ordered after that generation was published, so a reader that
    // sees one of these stores also sees the generation it has to retry on.
    std::atomic_thread_fence(std::memory_order_release);
    const uint64_t generation = generation_.load(std::memory_order_relaxed);
    const Anchor& current = anchors_[generation & 1];
    const uint64_t current_ticks = current.ticks.load(std::memory_order_relaxed);
    const uint64_t current_ns = current.ns.load(std::memory_order_relaxed);
    const uint64_t current_rate = current.ns_per_tick_q32.load(std::memory_order_relaxed);

    uint64_t ticks = 0, steady_ns = 0, wall_ns = 0;
    sample<std::chrono::steady_clock>(ticks, steady_ns);
    // The rate over everything since construction: steady_clock's own read jitter
    // shrinks against an ever longer span. A rate that disagrees with the last by
    // over 1% means the counter and steady_clock parted ways (a suspend that one
    // of them counted), so measuring starts over from here instead.
    if (ticks > base_ticks_ && steady_ns > base_steady_ns_) {
        const uint64_t measured = static_cast<uint64_t>(static_cast<double>(steady_ns - base_steady_ns_) *
                                                        4294967296.0 / static_cast<double>(ticks - base_ticks_));
        if (measured > rate_q32_ - rate_q32_ / 100 && measured < rate_q32_ + rate_q32_ / 100) {
            rate_q32_ = measured;
        } else {
            base_ticks_ = ticks;
            base_steady_ns_ = steady_ns;
        }
    }

    sample<std::chrono::system_clock>(ticks, wall_ns);
    const uint64_t projected = project(ticks, current_ticks, current_ns, current_rate);
    const int64_t error = static_cast<int64_t>(wall_ns - projected);
    const int64_t slew_limit = static_cast<int64_t>(resync_interval_ns_ / 1000); // 0.1% of the interval
    uint64_t anchor_ns = projected;
    uint64_t rate = rate_q32_;
    if (error > slew_limit || error < -slew_limit) {
        anchor_ns = wall_ns; // the wall clock jumped: follow it, as system_clock would
    } else {
        // Continuous at the anchor, and back on the wall clock one interval later.
        const double correction = static_cast<double>(error) / static_cast<double>(resync_interval_ns_);
        rate = static_cast<uint64_t>(static_cast<double>(rate_q32_) * (1.0 + correction));
    }

    Anchor& next = anchors_[(generation + 1) & 1];
    next.ticks.store(ticks, std::memory_order_relaxed);
    next.ns.store(anchor_ns, std::memory_order_relaxed);
    next.ns_per_tick_q32.store(rate, std::memory_order_relaxed);
    generation_.store(generation + 1, std::memory_order_release);
    resyncing_.store(false, std::memory_order_release);
    return true;
}

namespace detail {

/**
 * @brief A single-producer, single-consumer ring of variable-length records
 *
 * One logging thread writes it and the writer thread reads it. A record becomes
 * visible with one release store of the write position, and its space goes back
 * to the producer with one release store of the read position. try_reserve()
 * only hands out space the reader has released. When there isn't enough, it
 * fails and the caller drops the record. So the reader never sees a record that
 * is being rewritten, and record sizes are safe to keep inside the records. One
 * producer per ring also means two writers never overlap.
 *
 * The object is the whole ring: these three cache lines, then capacity() bytes
 * of data. It stores positions and no pointers, so it works at any address it
 * is mapped at, shared memory included. Build one with create() over memory you
 * own or allocate() on the heap, and read it through a ring_reader.
 *
 * A record is an 8-byte header holding its total size, then its payload,
 * rounded up to 8 bytes. A record that does not fit before the end of the data
 * leaves a wrap marker there and starts the next lap at offset 0, so a payload
 * is always contiguous.
 */
class producer_ring {
public:
    static constexpr uint32_t kLayoutVersion = 1;
    static constexpr uint32_t kRecordAlign = 8;
    static constexpr uint32_t kRecordHeader = 8;
    /// Size field value meaning the rest of this lap is unused.
    static constexpr uint32_t kWrapMarker = 0xFFFFFFFFu;

    struct deleter {
        void operator()(producer_ring* ring) const noexcept;
    };
    using pointer = std::unique_ptr<producer_ring, deleter>;

    /// Bytes a ring with @p capacity bytes of data occupies.
    static constexpr size_t block_size(uint64_t capacity) noexcept {
        return sizeof(producer_ring) + static_cast<size_t>(capacity);
    }

    /// Whether @p capacity can be used: a power of 2, at least 64 bytes.
    static constexpr bool valid_capacity(uint64_t capacity) noexcept {
        return capacity >= 64 && std::has_single_bit(capacity);
    }

    /**
     * @brief Build an empty ring in @p memory
     * @param memory block_size(capacity) bytes, 64-byte aligned
     * @param capacity Data bytes; see valid_capacity()
     */
    static producer_ring* create(void* memory, uint64_t capacity) noexcept {
        assert(valid_capacity(capacity));
        assert(reinterpret_cast<uintptr_t>(memory) % alignof(producer_ring) == 0);
        return ::new (memory) producer_ring(capacity);
    }

    /// A heap ring. With @p prefault, every page is touched now, so the first lap
    /// doesn't page fault on the logging thread; without, pages are faulted in as
    /// the first lap reaches them, and a ring that is never filled never costs
    /// its full size in memory.
    static pointer allocate(uint64_t capacity, bool prefault = true) {
        void* memory = ::operator new(block_size(capacity), std::align_val_t{alignof(producer_ring)});
        pointer ring{create(memory, capacity)};
        if (prefault) {
            ring->prefault();
        }
        return ring;
    }

    /// Touch every page of the data. Producer side, and only while the ring holds
    /// no unreleased record: it overwrites them.
    void prefault() noexcept { std::memset(data(), 0, static_cast<size_t>(capacity_)); }

    uint64_t capacity() const noexcept { return capacity_; }
    uint32_t layout_version() const noexcept { return layout_version_; }

    /// The largest payload one record can carry. A record is at most half the
    /// ring, so it and the end-of-lap space it may skip always fit in an empty ring.
    uint32_t max_payload() const noexcept {
        return static_cast<uint32_t>(std::min<uint64_t>(capacity_ / 2, UINT32_MAX - kRecordAlign)) - kRecordHeader;
    }

    // ---- producer side: one thread ----

    /**
     * @brief Space for one record's payload, or null if the ring is full
     * @param payload At most max_payload() bytes
     * @return Where to write the payload, 8-byte aligned. Nothing is visible to
     *         the reader until publish(). Null means taking the space would
     *         overwrite records the reader has not released; a caller that
     *         then gives the record up counts it with drop().
     */
    uint8_t* try_reserve(uint32_t payload) noexcept {
        assert(payload <= max_payload());
        const uint64_t size = (uint64_t{kRecordHeader} + payload + (kRecordAlign - 1)) & ~uint64_t{kRecordAlign - 1};
        const uint64_t pos = write_pos_.load(std::memory_order_relaxed); // only this thread writes it
        const uint64_t offset = pos & mask_;
        const uint64_t to_end = capacity_ - offset;
        const uint64_t skip = size <= to_end ? 0 : to_end;
        const uint64_t end = pos + skip + size;
        if (end - cached_read_pos_ > capacity_) [[unlikely]] {
            // The only load of the reader's line, so in steady state it never leaves the reader's core.
            cached_read_pos_ = read_pos_.load(std::memory_order_acquire);
            if (end - cached_read_pos_ > capacity_) {
                return nullptr;
            }
        }
        uint8_t* const base = data();
        if (skip != 0) {
            store_u32(base + offset, kWrapMarker);
        }
        const uint64_t start = (pos + skip) & mask_;
        store_u32(base + start, static_cast<uint32_t>(size));
        pending_end_ = end;
        return base + start + kRecordHeader;
    }

    /// Make the record try_reserve() handed out visible to the reader.
    void publish() noexcept {
        records_.store(records_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        write_pos_.store(pending_end_, std::memory_order_release);
    }

    /// Count a record given up because try_reserve() refused it.
    void drop() noexcept { drops_.store(drops_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }
    /// Records counted by drop().
    uint64_t drops() const noexcept { return drops_.load(std::memory_order_relaxed); }

    /// Where every record holding strings in the shared string ring ends, at most:
    /// the producer raises it before it reserves them. For statistics.
    void mark_shared_strings(uint64_t end) noexcept { shared_strings_end_.store(end, std::memory_order_relaxed); }
    uint64_t shared_strings_end() const noexcept { return shared_strings_end_.load(std::memory_order_relaxed); }
    /// Where the record try_reserve() handed out ends. Producer side.
    uint64_t reserved_end() const noexcept { return pending_end_; }

    /// While the producer spills elsewhere, the position its spilled records wait
    /// for: the reader holds them until it has released the ring up to here. Kept
    /// in the ring so a reader in another process sees it too.
    void set_spill_gate(uint64_t position) noexcept { spill_gate_.store(position, std::memory_order_release); }
    uint64_t spill_gate() const noexcept { return spill_gate_.load(std::memory_order_acquire); }

    // ---- either side ----

    /// Total bytes published so far.
    uint64_t written() const noexcept { return write_pos_.load(std::memory_order_acquire); }
    /// Total bytes the reader has handed back so far.
    uint64_t released() const noexcept { return read_pos_.load(std::memory_order_acquire); }
    /// Records published so far. For statistics: not ordered with written().
    uint64_t records() const noexcept { return records_.load(std::memory_order_relaxed); }
    /// Records the reader has handed back so far. Not ordered with released().
    uint64_t released_records() const noexcept { return released_records_.load(std::memory_order_relaxed); }

private:
    friend class ring_reader;

    explicit producer_ring(uint64_t capacity) noexcept : capacity_(capacity), mask_(capacity - 1) {}

    uint8_t* data() noexcept { return reinterpret_cast<uint8_t*>(this) + sizeof(producer_ring); }
    const uint8_t* data() const noexcept { return reinterpret_cast<const uint8_t*>(this) + sizeof(producer_ring); }

    static void store_u32(uint8_t* at, uint32_t value) noexcept { std::memcpy(at, &value, sizeof(value)); }
    static uint32_t load_u32(const uint8_t* at) noexcept {
        uint32_t value;
        std::memcpy(&value, at, sizeof(value));
        return value;
    }

    // Read-only once built, but for the rare shared-strings mark.
    alignas(64) uint32_t layout_version_ = kLayoutVersion;
    uint64_t capacity_;
    uint64_t mask_;
    std::atomic<uint64_t> shared_strings_end_{0};
    // Producer-owned: the reader only ever loads write_pos_.
    alignas(64) std::atomic<uint64_t> write_pos_{0};
    uint64_t pending_end_ = 0;      // what publish() moves write_pos_ to
    uint64_t cached_read_pos_ = 0;  // the last read_pos_ the producer looked at
    std::atomic<uint64_t> drops_{0};
    std::atomic<uint64_t> records_{0};
    std::atomic<uint64_t> spill_gate_{0};
    // Reader-owned: the producer only loads read_pos_, and only when the ring looks full.
    alignas(64) std::atomic<uint64_t> read_pos_{0};
    std::atomic<uint64_t> released_records_{0};
};

static_assert(std::atomic<uint64_t>::is_always_lock_free,
              "producer_ring must be lock-free: it is meant to be shared between processes");
static_assert(std::is_standard_layout_v<producer_ring> && sizeof(producer_ring) % 64 == 0,
              "producer_ring is a block layout: its data must start on a cache line");

inline void producer_ring::deleter::operator()(producer_ring* ring) const noexcept {
    ring->~producer_ring();
    ::operator delete(ring, std::align_val_t{alignof(producer_ring)});
}

/**
 * @brief The reading side of one producer_ring
 *
 * It lives outside the ring because its cursor is the reader's private state.
 * The producer never needs it and learns about free space only through
 * release(). Reading goes in batches. refresh() loads the write position once,
 * and every record up to it can be read without touching the producer's line
 * again. Nothing goes back to the producer until release(), so records stay
 * valid while they are in use.
 */
class ring_reader {
public:
    ring_reader() noexcept = default;
    explicit ring_reader(producer_ring& ring) noexcept
        : ring_(&ring), cursor_(ring.released()), batch_end_(cursor_), popped_(ring.released_records()) {}

    producer_ring* ring() const noexcept { return ring_; }

    /// Take in everything published since the last refresh(). Returns whether
    /// there is anything to read.
    bool refresh() noexcept {
        batch_end_ = ring_->write_pos_.load(std::memory_order_acquire);
        return cursor_ != batch_end_;
    }

    /**
     * @brief The next record's payload in this batch, or nothing when none is left
     *
     * The payload is the reserved size rounded up to 8 bytes, so a record that
     * needs an exact length has to carry it. Wrap markers are skipped. Each size
     * is checked before use: it must cover the header, be a multiple of 8, and
     * fit inside both the batch and the lap. A size that fails is counted in
     * corrupt() and ends the batch at the write position.
     */
    std::optional<std::span<const uint8_t>> peek() noexcept {
        const uint64_t capacity = ring_->capacity_;
        const uint8_t* const base = ring_->data();
        while (cursor_ != batch_end_) {
            const uint64_t offset = cursor_ & ring_->mask_;
            const uint64_t left = batch_end_ - cursor_;
            const uint32_t size = producer_ring::load_u32(base + offset);
            if (size == producer_ring::kWrapMarker) {
                const uint64_t to_end = capacity - offset;
                if (to_end > left) {
                    break;
                }
                cursor_ += to_end;
                continue;
            }
            if (size < producer_ring::kRecordHeader || size % producer_ring::kRecordAlign != 0 ||
                size > left || size > capacity - offset) {
                break;
            }
            current_size_ = size;
            return std::span<const uint8_t>{base + offset + producer_ring::kRecordHeader,
                                            size - producer_ring::kRecordHeader};
        }
        if (cursor_ != batch_end_) [[unlikely]] {
            ++corrupt_;
            cursor_ = batch_end_;
        }
        return std::nullopt;
    }

    /// Step past the record peek() returned. It stays readable until release().
    void pop() noexcept {
        assert(current_size_ != 0);
        cursor_ += current_size_;
        current_size_ = 0;
        ++popped_;
    }

    /// Hand every popped record's space back to the producer.
    void release() noexcept {
        ring_->released_records_.store(popped_, std::memory_order_relaxed);
        ring_->read_pos_.store(cursor_, std::memory_order_release);
    }

    /// Whether everything the producer had published at refresh() has been popped.
    bool batch_done() const noexcept { return cursor_ == batch_end_; }

    /// Hand back everything published so far unread.
    void skip() noexcept {
        cursor_ = batch_end_ = ring_->written();
        popped_ = ring_->records();
        current_size_ = 0;
        release();
    }

    /// Batches cut short by an impossible record size.
    uint64_t corrupt() const noexcept { return corrupt_; }

private:
    producer_ring* ring_ = nullptr;
    uint64_t cursor_ = 0;
    uint64_t batch_end_ = 0;
    uint32_t current_size_ = 0;
    uint64_t corrupt_ = 0;
    uint64_t popped_ = 0;
};

/// How a log argument is passed to an out-of-line function: scalars by value.
template<typename T>
using cold_arg_t = std::conditional_t<std::is_scalar_v<std::remove_cvref_t<T>>, std::remove_cvref_t<T>, T&&>;

/// Bytes an argument of type T copies into the record (thread rings) or the
/// string ring: text and binary payloads, as opposed to scalars and pointers.
template<typename T>
inline constexpr bool is_copied_string_v = [] {
    using B = std::remove_cvref_t<T>;
    using D = std::decay_t<T>;
    return std::is_same_v<D, BinaryView> || std::is_same_v<D, std::string> ||
           std::is_same_v<D, std::string_view> || std::is_same_v<D, const char*> ||
           std::is_same_v<D, char*> ||
           (std::is_array_v<B> && std::is_same_v<std::remove_cv_t<std::remove_extent_t<B>>, char>);
}();

/// Whether enqueue_argument() stores a T through std::to_string in the shared
/// string ring, so a thread ring's record refers to it there.
template<typename T>
inline constexpr bool uses_string_ring_v = [] {
    using D = std::decay_t<T>;
    if constexpr (is_copied_string_v<T> || std::is_same_v<D, bool> || std::is_same_v<D, char> ||
                  std::is_same_v<D, unsigned char> || std::is_same_v<D, wchar_t> ||
                  std::is_floating_point_v<D> || std::is_pointer_v<D> ||
                  std::is_same_v<D, std::chrono::system_clock::time_point>) {
        return false;
    } else if constexpr (std::is_enum_v<D>) {
        return uses_string_ring_v<std::underlying_type_t<D>>;
    } else if constexpr (std::is_integral_v<D>) {
        return sizeof(D) > sizeof(int64_t);
    } else {
        return true; // a class converting to an arithmetic type, e.g. std::atomic<int>
    }
}();

/**
 * @brief A thread's claim on a producer_ring in Logger's registry (thread rings)
 *
 * A slot keeps its ring after its thread exits, so the next thread to claim the
 * slot reuses the ring instead of allocating one. Free -> Claimed (one CAS by
 * the claiming thread) -> Active -> Orphaned (thread exit). Once drained, an
 * orphaned slot goes back to Free (the writer) or straight to Claimed (a new
 * thread); both are CASes, so only one wins.
 *
 * A slot belongs to an OS thread, not to a module's thread_local: a thread that
 * logs from the host and from a plugin sharing its Logger finds the same slot
 * from both, so it has one ring and one order. Its state is therefore kept here,
 * where every module sees it.
 */
struct alignas(64) thread_ring_slot {
    static constexpr uint32_t kFree = 0;
    static constexpr uint32_t kClaimed = 1;
    static constexpr uint32_t kActive = 2;
    static constexpr uint32_t kOrphaned = 3;

    // Read by the writer and by claiming threads.
    std::atomic<uint32_t> state{kFree};
    std::atomic<producer_ring*> ring{nullptr};
    std::atomic<uint64_t> owner{0}; // os_thread_id() of the thread holding it
    /// Changes whenever the slot is claimed or orphaned. Each module's
    /// thread_ring_tls caches it and checks it on every call: an exit hook can run
    /// while its thread lives on (a plugin unloaded), and the ring must not stay in
    /// use once another thread may take it over.
    std::atomic<uint64_t> ticket{0};
    // The owning thread's alone, from whichever module it logs.
    alignas(64) uint64_t spill_end = 0; // past its last spilled entry in the shared queue; 0 when none is pending
    uint32_t spill_check = 0;           // spilled calls left before looking at the writer's progress again
    bool prefaulted = false;            // every page of the ring touched once (Logger::prepare_thread())

    ~thread_ring_slot() {
        if (producer_ring* r = ring.load(std::memory_order_relaxed)) {
            producer_ring::deleter{}(r);
        }
    }
};

/// A logging thread's ring, checked on every call. Trivial and constant-initialized,
/// so reading it costs no thread_local init guard.
struct thread_ring_tls {
    const void* owner;      // the Logger this ring belongs to
    uint64_t generation;    // that Logger's ring_generation_ at the time
    producer_ring* ring;    // null: the registry was full, log through the shared ring
    thread_ring_slot* slot; // ring's registry slot
    uint64_t ticket;        // slot->ticket when this module attached
    uint32_t thread_id;
};
inline constinit thread_local thread_ring_tls tls_thread_ring{nullptr, 0, nullptr, nullptr, 0, 0};

/// A thread that found every ring taken. Kept by the Logger rather than in one
/// module's thread_local, so all of the thread's modules stay on the shared rings.
struct ring_fallback {
    uint64_t owner; // os_thread_id()
    ring_fallback* next;
};

/// Marks the thread's slot orphaned when the thread exits, or when the module
/// that claimed it unloads first. Only the claiming module sets it up, when it
/// claims the slot. The logging path never touches it.
struct thread_ring_exit {
    thread_ring_slot* slot = nullptr;
    const std::atomic<uint64_t>* generation_source = nullptr;
    uint64_t generation = 0;

    ~thread_ring_exit() {
        // A changed generation means the registry was torn down: leave it alone.
        if (slot && generation_source->load(std::memory_order_acquire) == generation) {
            slot->ticket.fetch_add(1, std::memory_order_relaxed); // before anyone may take it over
            slot->state.store(thread_ring_slot::kOrphaned, std::memory_order_release);
        }
    }
};
inline thread_local thread_ring_exit tls_thread_ring_exit;

/// Bytes of a LogEntry before its args, the smallest ring record that can hold an entry.
inline constexpr size_t kEntryHeaderBytes = offsetof(LogEntry, args);

/// The writer thread's view of one registry slot.
struct ring_view {
    producer_ring* ring = nullptr;
    ring_reader reader;
    const uint8_t* head = nullptr; // peeked record, not yet dispatched
    uint32_t head_size = 0;
    uint64_t head_timestamp = 0;
    int64_t last_poll_ns = 0;      // when refresh() last found records
    uintptr_t delta = 0;           // remote: this mapping's address minus the producer's
    bool gated = false;            // wait out the poll interval before the next refresh()
    bool remote = false;           // a producer process's ring: its addresses need translating

    /// Peek the batch's next record into head. False if there is none.
    bool hold_next() noexcept {
        const auto payload = reader.peek();
        if (!payload) {
            reader.release(); // a corrupt batch was skipped
            return false;
        }
        head = payload->data();
        head_size = static_cast<uint32_t>(payload->size());
        // A record too short for an entry is corrupt, and dispatch_ring_head()
        // drops it. Don't read its timestamp, since the record can end at the end
        // of the ring or of a producer's mapping. Its timestamp stays 0, so it goes first.
        head_timestamp = 0;
        if (head_size >= kEntryHeaderBytes) [[likely]] {
            std::memcpy(&head_timestamp, head + offsetof(LogEntry, timestamp), sizeof(head_timestamp));
        }
        return true;
    }
};

/**
 * @brief The writer's half of the park handshake for thread rings
 *
 * A producer publishes to its ring with a plain release store, then checks
 * writer_parked_. Without a fence between the two, it can miss a writer that is
 * parking. Instead of a fence on every log call, the parking writer issues a
 * process-wide barrier (FlushProcessWriteBuffers, membarrier) before it re-checks
 * the rings. Returns false where that is unavailable, and producers then fence.
 */
inline bool writer_barrier_available() noexcept {
#if SLICK_LOGGER_TSAN
    return false; // TSan cannot see the barrier
#elif defined(_WIN32)
    return true;
#elif defined(__linux__) && defined(__NR_membarrier)
    static const bool registered = ::syscall(__NR_membarrier, 1 << 4 /* REGISTER_PRIVATE_EXPEDITED */, 0, 0) == 0;
    return registered;
#else
    return false;
#endif
}

inline void writer_barrier() noexcept {
#if SLICK_LOGGER_TSAN
    std::atomic_thread_fence(std::memory_order_seq_cst);
#elif defined(_WIN32)
    ::FlushProcessWriteBuffers();
#elif defined(__linux__) && defined(__NR_membarrier)
    ::syscall(__NR_membarrier, 1 << 3 /* PRIVATE_EXPEDITED */, 0, 0);
#else
    std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}

/// A StringRef holding a shared string ring index, not an address. Set in shared
/// memory only, where a ring record holds both; no user-space address has this bit.
inline constexpr uint64_t kStringRingRef = uint64_t{1} << 63;

/// One process's claim in the shared-memory registry.
struct alignas(64) shm_registry_slot {
    static constexpr uint32_t kFree = 0;
    static constexpr uint32_t kClaiming = 1; // a producer is building its segment
    static constexpr uint32_t kActive = 2;
    static constexpr uint32_t kClosing = 3;  // shut down: the collector drains it, then frees it

    /// State in the low 32 bits, generation in the high 32: one CAS changes both,
    /// so a slot freed and claimed again never passes for the one a CAS expects.
    std::atomic<uint64_t> control{0};
    std::atomic<uint32_t> pid{0};
    std::atomic<uint64_t> start_time{0}; // process_start_time(pid)

    static constexpr uint32_t state_of(uint64_t control) noexcept { return static_cast<uint32_t>(control); }
    static constexpr uint32_t generation_of(uint64_t control) noexcept { return static_cast<uint32_t>(control >> 32); }
    static constexpr uint64_t make(uint32_t state, uint32_t generation) noexcept {
        return (uint64_t{generation} << 32) | state;
    }
};

/**
 * @brief The registry segment, "<shared_memory_name>.reg"
 *
 * A producer process with thread rings claims a slot here and creates its ring
 * segment, "<shared_memory_name>.r<slot>". The collector finds them here. Zeroed
 * memory is its empty state; the creator writes the header, then sets ready.
 */
struct shm_registry {
    static constexpr uint64_t kMagic = 0x4745524C474B4C53ull; // "SLKGLREG"
    static constexpr uint32_t kLayoutVersion = 1;
    static constexpr uint32_t kSlotCount = 64;

    alignas(64) std::atomic<uint32_t> ready;
    uint32_t layout_version;
    uint64_t magic;
    uint32_t slot_count;
    /// Bumped when a producer claims or closes a slot, so the collector looks at once.
    std::atomic<uint64_t> changes;
    /// Bumped when a producer raises a ring's shared-strings mark; see Logger::string_epoch_.
    std::atomic<uint64_t> string_epoch;
    /// The attached collector, (pid << 32) | low 32 bits of its start time, or 0.
    alignas(64) std::atomic<uint64_t> collector;
    /// The collector's read cursor on the shared entry queue: a spilling producer
    /// goes back to its ring once this passes its last spill.
    alignas(64) std::atomic<uint64_t> read_index;
    shm_registry_slot slots[kSlotCount];
};

/// A producer process's ring segment: this header, then ring_count rings.
struct alignas(64) shm_ring_segment {
    static constexpr uint64_t kMagic = 0x474E524C474B4C53ull; // "SLKGLRNG"
    static constexpr uint32_t kLayoutVersion = 1;
    static constexpr uint32_t kMaxRings = 64;

    uint64_t magic;
    uint32_t layout_version;
    uint32_t ring_layout_version; // producer_ring::kLayoutVersion
    uint32_t generation;          // the registry slot's when this was built
    uint32_t ring_count;
    uint64_t ring_capacity;
    /// Where the producer mapped the segment. Its ring records hold addresses in
    /// that mapping, which the collector shifts into its own.
    uint64_t producer_base;
    uint32_t record_layout; // record_layout_of(): both sides must read a record alike

    /// What a record's layout depends on: the LogEntry header and LogArgument sizes.
    static constexpr uint32_t record_layout_of() noexcept {
        return static_cast<uint32_t>(offsetof(LogEntry, args) << 16 | sizeof(LogArgument));
    }
    static constexpr size_t bytes(uint32_t count, uint64_t capacity) noexcept {
        return sizeof(shm_ring_segment) + size_t{count} * producer_ring::block_size(capacity);
    }
    producer_ring* ring(uint32_t index) noexcept {
        return reinterpret_cast<producer_ring*>(reinterpret_cast<uint8_t*>(this) + sizeof(shm_ring_segment) +
                                                size_t{index} * producer_ring::block_size(ring_capacity));
    }
};

/// A collector's registry lease: its pid and the low 32 bits of its start time.
inline uint64_t collector_lease(uint32_t pid) noexcept {
    return (uint64_t{pid} << 32) | static_cast<uint32_t>(process_start_time(pid));
}

inline bool collector_lease_running(uint64_t lease) noexcept {
    const uint32_t pid = static_cast<uint32_t>(lease >> 32);
    if (!process_running(pid, 0)) {
        return false;
    }
    const uint32_t start = static_cast<uint32_t>(process_start_time(pid));
    return start == 0 || start == static_cast<uint32_t>(lease);
}

/// A shared-memory spill's pid until the writer restores it: registry slot, ring,
/// then the low bits of the slot's generation.
inline constexpr uint32_t kRouteSlotBits = 6;
inline constexpr uint32_t kRouteRingBits = 6;
inline constexpr uint32_t kRouteGenerationMask = (1u << (32 - kRouteSlotBits - kRouteRingBits)) - 1;
static_assert(shm_registry::kSlotCount == 1u << kRouteSlotBits &&
              shm_ring_segment::kMaxRings == 1u << kRouteRingBits);

/// The collector's view of one producer process.
struct remote_producer {
    slick::shm::shared_memory segment;
    std::unique_ptr<ring_view[]> views; // null while nothing is attached
    uint32_t ring_count = 0;
    uint32_t generation = 0;            // the registry slot's, while attached
    uint32_t pid = 0;
    uint64_t start_time = 0;
    bool closing = false;               // nothing more is coming: detach once drained
    bool owns_slot = true;              // the registry slot still names it: free it on detach
    // A slot seen in kClaiming: freed if it stays so, and its claimer is gone.
    uint64_t claiming_control = 0;
    int64_t claiming_since_ns = 0;
    uint32_t refused_generation = 0; // a segment another build made: warned about once
};

} // namespace detail

/// What a log call does when its thread's ring is full; see LogConfig::thread_ring_full.
enum class RingFullPolicy : uint8_t {
    /// Write the entry to the shared rings until the writer catches up. Nothing
    /// is lost unless those fill too, but each such call runs at shared-path cost.
    Spill,
    /// Drop the entry and count it in LogStats::entry_loss_count. The call stays
    /// cheap, and the ring keeps its oldest entries.
    Drop
};

/**
 * @brief Configuration struct for initializing the logger
 */
struct LogConfig {
    std::vector<std::shared_ptr<ISink>> sinks;
    LogLevel min_level = LogLevel::L_TRACE;
    size_t log_queue_size = 65536;
    size_t string_buffer_size = 1 << 24; // 16MB
    /// Minimum bytes one string ring reservation consumes; every stored string is
    /// rounded up to a multiple of it. Larger values shrink the ring's control
    /// array (16 bytes per unit) and keep concurrent producers off each other's
    /// cache lines; smaller values fit more short strings into the ring. Rounded
    /// up to a power of 2, 0 reads as 1, and clamped to string_buffer_size. 1
    /// restores the one-unit-per-byte layout of earlier releases.
    ///
    /// In shared-memory mode the process that creates the segment decides: an
    /// attaching process adopts the segment's value and ignores its own.
    uint32_t string_items_per_slot = kDefaultStringItemsPerSlot;
    bool include_source_location = true;

    // ---- Multi-process (shared memory) settings; ignored when mode is Local ----

    /// Where the ring buffers live and what role this logger plays.
    QueueMode mode = QueueMode::Local;
    /// Name of the shared memory segment. Required when mode is not Local.
    /// Must be 1-24 characters of [A-Za-z0-9_]; a "_str" suffixed companion
    /// segment holds the string ring, and the combined name has to stay within
    /// the shortest platform limit (31 characters on macOS).
    std::string shared_memory_name;
    /// Optional short label identifying this process in the output, e.g. "feed".
    /// Truncated to SLICK_LOGGER_TAG_SIZE - 1 characters.
    std::string process_tag;
    /// Collector only. When true, a collector attaching to a segment that already
    /// holds entries picks up everything still resident in the ring instead of
    /// starting at the current write cursor. This is what makes it safe to start
    /// producers before the collector. Set false when a restarting collector must
    /// not re-emit entries a previous instance already wrote.
    bool collect_backlog = true;
    /// Collector only. A producer that is killed between reserve() and publish()
    /// leaves a hole that would stall the collector forever. After this long with
    /// no progress while entries are known to be reserved ahead, the collector
    /// skips the stalled slot. Zero disables the recovery.
    uint32_t stalled_entry_timeout_ms = 5000;

    /// Line layout applied to every sink that has no pattern of its own.
    /// See PatternFormatter for the flags.
    ///
    /// Empty means "do not change the current default", not "use the built-in
    /// layout", so `set_pattern(p)` followed by `init(config)` keeps `p`. On a
    /// logger that has never been given a pattern (including one just past
    /// reset(), which clears it), that amounts to the built-in layout. To drop a
    /// pattern without resetting, call `set_pattern("")`.
    std::string pattern;

    // ---- Statistics; all inert unless enable_stats is true ----

    /// Run the background statistics thread. It samples the queue cursors, never
    /// touches a sink and never logs, so it cannot perturb what it measures.
    ///
    /// The producer path is unaffected either way. The one cost of enabling this
    /// falls on the writer thread, which then reads the two ring reservation
    /// cursors once per drained batch to publish the string-ring frontier. It
    /// never looks inside an entry to do it; see LogStats.
    bool enable_stats = false;
    /// Where the statistics CSV is written. Leave empty to run the thread for
    /// stats_snapshot() alone and write no file.
    std::filesystem::path stats_file;
    /// How often a row is appended and a snapshot published.
    uint32_t stats_interval_ms = 1000;
    /// How often the queue-depth gauges are sampled between reports.
    ///
    /// Depth is instantaneous: read only once per report, a burst that fills the
    /// ring and drains again in between is never seen at all. Sampling faster and
    /// reporting the peak is what makes LogStats::entry_queue_pct_max meaningful.
    /// Clamped into [1, stats_interval_ms]; setting it equal to stats_interval_ms
    /// turns oversampling off.
    ///
    /// This is also how quickly the thread notices shutdown, so a long reporting
    /// interval never delays shutdown() by more than one tick.
    uint32_t stats_sample_interval_ms = 10;
    /// Roll the CSV to "<stem>.1.csv" once it reaches this size, so a long-running
    /// process cannot fill a disk. Zero lets it grow without bound.
    size_t stats_max_file_size = 16 * 1024 * 1024;

    // ---- Timestamps ----
    // New members go at the end: LogConfig is an aggregate, so inserting one
    // earlier would silently shift every positional initializer written against
    // an older release.

    /// Where entry timestamps come from. See ITimestamper and
    /// Logger::set_timestamper().
    ///
    /// Null means "do not change the current timestamper", the same rule as
    /// pattern above, so `set_timestamper(t)` followed by `init(config)` keeps
    /// `t`. On a logger that has never been given one (including one just past
    /// reset()), that amounts to std::chrono::system_clock.
    std::shared_ptr<ITimestamper> timestamper;

    // ---- Per-thread rings; Local mode and SharedProducer ----

    /// Give every logging thread its own ring, so producers share no cache line.
    /// A record carries its strings inline. Threads past max_thread_rings use the
    /// shared rings above, as do the strings of a record over half a ring; a full
    /// ring does what thread_ring_full says. Entries from one thread stay in
    /// order; across threads they are merged by timestamp. A SharedProducer keeps
    /// its rings in a shared-memory segment of its own, sized by the shared_*
    /// fields below; a SharedCollector logs through the shared rings.
    bool thread_rings = SLICK_LOGGER_DEFAULT_THREAD_RINGS;
    /// Bytes per thread ring, rounded up to a power of 2, at least 4 KiB. Pages are
    /// faulted in as the ring fills, so an idle thread's ring costs little memory.
    size_t thread_ring_size = 4 << 20;
    /// Rings before further threads fall back to the shared rings.
    uint32_t max_thread_rings = 64;
    /// How long the writer leaves a busy ring alone after draining it, so it does
    /// not pull the cache lines the producer is writing. 0 polls continuously.
    uint32_t writer_poll_interval_us = 5;
    /// What a log call does when its thread's ring is full.
    RingFullPolicy thread_ring_full = RingFullPolicy::Spill;
    /// SharedProducer: rings in this process's segment, at most 64. Threads past
    /// them log through the shared rings.
    uint32_t shared_thread_rings = 16;
    /// SharedProducer: bytes per ring in the segment, as thread_ring_size.
    size_t shared_thread_ring_size = 1 << 20;
};

/**
 * @brief Singleton Logger class
 */
class Logger {
public:
    static Logger& instance();

    /**
     * @brief Initialize the logger with a log file path
     * @param log_file Path to the log file
     * @param log_queue_size Size of the internal log queue (must be power of 2, default 65536)
     * @param string_buffer_size Size of the internal string buffer (must be power of 2, default 16777216)
     */
    void init(const std::filesystem::path& log_file, size_t log_queue_size = 65536, size_t string_buffer_size = 1 << 24);

    /**
     * @brief Initialize the logger with a configuration struct
     * @param config LogConfig struct with sinks and settings
     *
     * Also the entry point for multi-process logging: set config.mode to
     * QueueMode::SharedCollector in the process that owns the sinks and
     * QueueMode::SharedProducer in every process that only emits log entries,
     * with the same config.shared_memory_name in all of them. Startup order does
     * not matter; whichever process gets there first creates the segments.
     */
    void init(const LogConfig& config);

    /**
     * @brief Get the queue mode this logger was initialized with
     */
    QueueMode mode() const noexcept { return mode_; }

    /**
     * @brief Get the shared memory segment name, empty unless mode() is a shared role
     */
    const std::string& shared_memory_name() const noexcept { return shm_name_; }

    /**
     * @brief Initialize the logger with sinks that were already added; add them before calling this
     * @param queue_size Size of the internal log queue (must be power of 2, default 65536)
     * @param string_buffer_size Size of the internal string buffer (must be power of 2, default 16777216)
     */
    void init(size_t queue_size = 65536, size_t string_buffer_size = 1 << 24);
    
    /**
     * @brief Add a log sink
     * @param sink Shared pointer to a sink implementing ISink interface
     */
    void add_sink(std::shared_ptr<ISink> sink);

    /** 
     * @brief Clear all existing sinks
     */
    void clear_sinks();
    
    /**
     * @brief Add a console sink with optional color and error stream settings
     * @param use_colors Whether to use colors in console output (default true)
     * @param use_stderr_for_errors Whether to send warnings and errors to stderr (default true)
     * @param name Optional name for the sink
     */
    void add_console_sink(bool use_colors = true, bool use_stderr_for_errors = true, std::string&& name = "");

    /**
     * @brief Add a console sink with custom timestamp format and optional color and error stream settings
     * @param timestamp_format Predefined timestamp format enum
     * @param use_colors Whether to use colors in console output (default true)
     * @param use_stderr_for_errors Whether to send warnings and errors to stderr (default true)
     * @param name Optional name for the sink
     */
    void add_console_sink(TimestampFormatter::Format timestamp_format, bool use_colors = true, bool use_stderr_for_errors = true, std::string&& name = "");

    /**
     * @brief Add a console sink with custom timestamp format string and optional color and error stream settings
     * @param custom_timestamp_format Custom timestamp format string
     * @param use_colors Whether to use colors in console output (default true)
     * @param use_stderr_for_errors Whether to send warnings and errors to stderr (default true)
     * @param name Optional name for the sink
     */
    void add_console_sink(const std::string& custom_timestamp_format, bool use_colors = true, bool use_stderr_for_errors = true, std::string&& name = "");
    
    /**
     * @brief Add a file sink
     * @param path Path to the log file
     * @param name Optional name for the sink
     */
    void add_file_sink(const std::filesystem::path& path, std::string&& name = "");

    /**
     * @brief Add a file sink with custom timestamp format
     * @param path Path to the log file
     * @param timestamp_format Predefined timestamp format enum
     * @param name Optional name for the sink
     */
    void add_file_sink(const std::filesystem::path& path, TimestampFormatter::Format timestamp_format, std::string&& name = "");

    /**
     * @brief Add a file sink with custom timestamp format string
     * @param path Path to the log file
     * @param custom_timestamp_format Custom timestamp format string
     * @param name Optional name for the sink
     */
    void add_file_sink(const std::filesystem::path& path, const std::string& custom_timestamp_format, std::string&& name = "");
    
    /**
     * @brief Add a rotating file sink
     * @param path Base path to the log file
     * @param config Rotation configuration
     * @param name Optional name for the sink
     */
    void add_rotating_file_sink(const std::filesystem::path& path, const RotationConfig& config, std::string&& name = "");

    /**
     * @brief Add a rotating file sink with custom timestamp format
     * @param path Base path to the log file
     * @param config Rotation configuration
     * @param timestamp_format Predefined timestamp format enum
     * @param name Optional name for the sink
     */
    void add_rotating_file_sink(const std::filesystem::path& path, const RotationConfig& config, TimestampFormatter::Format timestamp_format, std::string&& name = "");

    /**
     * @brief Add a rotating file sink with custom timestamp format string
     * @param path Base path to the log file
     * @param config Rotation configuration
     * @param custom_timestamp_format Custom timestamp format string
     * @param name Optional name for the sink
     */
    void add_rotating_file_sink(const std::filesystem::path& path, const RotationConfig& config, const std::string& custom_timestamp_format, std::string&& name = "");
    
    /**
     * @brief Add a daily file sink
     * @param path Base path to the log file
     * @param name Optional name for the sink
     * @param config Optional Rotation configuration (uses default if not provided)
     */
    void add_daily_file_sink(const std::filesystem::path& path, const RotationConfig& config = {}, std::string&& name="");

    /**
     * @brief Add a daily file sink with custom timestamp format
     * @param path Base path to the log file
     * @param config Rotation configuration
     * @param timestamp_format Predefined timestamp format enum
     * @param name Optional name for the sink
     */
    void add_daily_file_sink(const std::filesystem::path& path, const RotationConfig& config, TimestampFormatter::Format timestamp_format, std::string&& name = "");

    /**
     * @brief Add a daily file sink with custom timestamp format string
     * @param path Base path to the log file
     * @param config Rotation configuration
     * @param custom_timestamp_format Custom timestamp format string
     * @param name Optional name for the sink
     */
    void add_daily_file_sink(const std::filesystem::path& path, const RotationConfig& config, const std::string& custom_timestamp_format, std::string&& name = "");

    /**
     * @brief Add a binary sink that writes raw payloads to a file
     * @param path Path to the binary file
     * @param name Optional name for the sink
     * @return The sink, ready to pass to the LOG_SINK_* macros
     *
     * Returns the sink instead of void. Unlike the text sinks, a binary sink is
     * addressed directly at every call site, so handing it back saves a
     * get_sink() round trip.
     */
    std::shared_ptr<BinarySink> add_binary_sink(const std::filesystem::path& path, std::string&& name = "");

    /**
     * @brief Add a sink that writes entries in binary, rendered later by slick_log_decode
     * @param path Path to the encoded file; appended to if it exists
     * @param name Optional name for the sink
     * @return The sink, for set_text_table_limit() or the LOG_SINK_* macros
     */
    std::shared_ptr<EncodedFileSink> add_encoded_file_sink(const std::filesystem::path& path,
                                                           std::string&& name = "");

    /// add_encoded_file_sink() with size rotation, like add_rotating_file_sink().
    std::shared_ptr<RotatingEncodedFileSink> add_rotating_encoded_file_sink(const std::filesystem::path& path,
                                                                            const RotationConfig& config,
                                                                            std::string&& name = "");

    /// add_encoded_file_sink() with date rotation, like add_daily_file_sink().
    std::shared_ptr<DailyEncodedFileSink> add_daily_encoded_file_sink(const std::filesystem::path& path,
                                                                      const RotationConfig& config,
                                                                      std::string&& name = "");

    /**
     * @brief Set the line layout for every sink that has no pattern of its own
     * @param pattern An spdlog-style pattern; empty restores the built-in layout
     * @throws std::invalid_argument if the pattern contains an unknown flag,
     *         in which case no sink is changed
     *
     * Applies to sinks already registered and to any added afterwards, so it can
     * be called before or after the add_*_sink() calls. A sink configured through
     * ISink::set_pattern() keeps its own layout and is never overwritten here.
     *
     * @code
     * Logger::instance().set_pattern("%T.%e %^%-5l%$ [%s:%#] %v");
     * @endcode
     *
     * See PatternFormatter for the full flag list.
     */
    void set_pattern(std::string_view pattern);

    /// The logger-wide default pattern, or empty when none is set.
    std::string_view pattern() const noexcept {
        return default_pattern_ ? std::string_view{default_pattern_->pattern()}
                                : std::string_view{};
    }

    /**
     * @brief Replace the source of entry timestamps
     * @param timestamper The new source; null restores std::chrono::system_clock
     *
     * Safe to call while the logger is running: logging threads read the
     * timestamper through one atomic pointer, so a swap takes no lock and
     * blocks no one. A thread caught mid-call keeps using the previous
     * timestamper for that one entry, which is why a replaced timestamper is
     * kept alive until reset() rather than freed here.
     *
     * Like set_pattern(), call it from one thread at a time.
     *
     * @code
     * class SimClock : public ITimestamper {
     * public:
     *     uint64_t now() noexcept override { return sim_time_ns_.load(std::memory_order_relaxed); }
     *     std::atomic<uint64_t> sim_time_ns_{0};
     * };
     * Logger::instance().set_timestamper(std::make_shared<SimClock>());
     * @endcode
     */
    void set_timestamper(std::shared_ptr<ITimestamper> timestamper);

    /**
     * @brief Use a callable as the source of entry timestamps
     * @param fn Called with no arguments; returns nanoseconds since the Unix epoch
     *
     * Takes a lambda with captures, a function or a function pointer, so a
     * stateful clock needs no class of its own. The same rules as the
     * ITimestamper overload apply, and fn must not throw.
     *
     * @code
     * Logger::instance().set_timestamper([&sim]() noexcept { return sim.now_ns(); });
     * @endcode
     */
    template<typename F>
        requires std::is_invocable_r_v<uint64_t, std::decay_t<F>&>
    void set_timestamper(F&& fn) {
        set_timestamper(std::make_shared<detail::callable_timestamper<std::decay_t<F>>>(
            std::forward<F>(fn)));
    }

    /**
     * @brief Use a std::chrono-style clock as the source of entry timestamps
     *
     * Any type with a static now() returning a time_point works, such as a TSC
     * clock of your own. Mind its epoch: entries are rendered as time since the
     * Unix epoch, so std::chrono::steady_clock (which counts from boot) prints
     * dates in 1970, and std::chrono::utc_clock (which counts leap seconds)
     * prints times that run ahead of the wall clock.
     *
     * @code
     * Logger::instance().set_timestamper<MyTscClock>();
     * @endcode
     */
    template<typename Clock>
        requires requires { Clock::now().time_since_epoch(); }
    void set_timestamper() {
        set_timestamper([]() noexcept { return detail::clock_timestamp<Clock>(); });
    }

    /// The timestamper in use, or null while the system_clock default is.
    std::shared_ptr<ITimestamper> timestamper() const noexcept { return timestamper_; }

    /**
     * @brief The current time on the clock entries are stamped with
     * @return Nanoseconds since the Unix epoch, from the active timestamper
     *
     * What the next log entry would be stamped with, so a caller can compare
     * against LogEntry::timestamp and LogStats::timestamp_ns.
     */
    uint64_t current_timestamp() const noexcept {
        // Acquire pairs with the release in set_timestamper(), so whatever the
        // timestamper set up before it was installed is visible here. On x86
        // this is a plain load; the default path then costs one predictable
        // branch and calls system_clock directly, with no virtual call.
        ITimestamper* const timestamper = active_timestamper_.load(std::memory_order_acquire);
        return timestamper ? timestamper->now()
                           : detail::clock_timestamp<std::chrono::system_clock>();
    }

    /**
     * @brief Get the first sink of the given type
     * @return The sink, or null if no sink of that type exists
     */
    template<typename SinkT>
    std::shared_ptr<ISink> get_sink() const noexcept;

    /**
     * @brief Get the sink by name
     * @return The sink, or null if no sink has that name
     */
    std::shared_ptr<ISink> get_sink(std::string_view name) const noexcept;

    /**
     * @brief The most recent statistics sample
     * @return The last published LogStats, or a zeroed one when statistics are off
     *
     * Safe to call from any thread and at any time, including before init() and
     * after shutdown(): it returns a copy of an immutable published sample, so no
     * reader can observe a half-written one.
     *
     * shutdown() clears the published sample, so this reads zeroed once the
     * logger is stopped rather than serving the finished run's numbers. Read them
     * before shutting down if you want them.
     *
     * Never touches the logging hot path. It is not, however, guaranteed
     * wait-free: the sample is held in a detail::atomic_shared_ptr, which is
     * lock-free only where the implementation says so (MSVC and libc++ both use
     * an internal lock), so a caller can briefly contend with the once-per-interval
     * publish. That is the price of a snapshot that is race-free by the memory
     * model rather than merely in practice; see publish_stats().
     *
     * Enable the sampling with LogConfig::enable_stats.
     *
     * @code
     * const auto stats = Logger::instance().stats_snapshot();
     * if (stats.entry_queue_pct_max > 80.0) { ... }
     * @endcode
     */
    LogStats stats_snapshot() const noexcept;

    /**
     * @brief Get the current log level
     * @return Current LogLevel
     */
    LogLevel get_level() const noexcept {
        return log_level_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Set the minimum log level
     * @param level Minimum LogLevel to set
     */
    void set_level(LogLevel level) {
        log_level_.store(level, std::memory_order_release);
    }

    /**
     * @brief Set whether LOG_* macro output includes the macro call-site file and line
     * @param enabled True to include source location, false to omit it
     */
    void set_source_location_enabled(bool enabled) noexcept {
        set_source_location_options(enabled);
    }

    /**
     * @brief Check whether LOG_* macro output includes the macro call-site file and line
     * @return true if source location output is enabled
     */
    bool source_location_enabled() const noexcept {
        return (source_location_options_.load(std::memory_order_relaxed) & kSourceLocationEnabled) != 0;
    }

    /**
     * @brief Fast-path level check for LOG_* macros
     * @param level LogLevel being tested
     * @return true if the logger is running and accepts the level
     */
    bool should_log(LogLevel level) const noexcept {
        return running_.load(std::memory_order_relaxed)
            && log_queue_
            && level >= log_level_.load(std::memory_order_relaxed);
    }

    /**
     * @brief Log a message with a specific log level and format
     * @param level LogLevel of the message
     * @param format Format string (printf-style)
     * @param args Arguments for the format string
     */
    template<typename FormatT, typename... Args>
    void log(LogLevel level, FormatT&& format, Args&&... args);

    /**
     * @brief Compile-time source location data used by the LOG_* macro fast path
     */
    struct StaticSourceLocation {
        const char* file_name;
        uint32_t file_length; // so neither the producer nor the writer runs strlen on it

        consteval StaticSourceLocation(const char* static_file_name) noexcept
            : file_name(static_file_name),
              file_length(static_file_name ? static_cast<uint32_t>(std::char_traits<char>::length(static_file_name)) : 0) {
        }
    };

    static consteval StaticSourceLocation static_source_location(const char* file_name) noexcept {
        return StaticSourceLocation{file_name};
    }

    /**
     * @brief Log a message with a source location
     * @param level LogLevel of the message
     * @param file_path Source file path; basename extracted and copied before the entry is queued
     * @param line Source line
     * @param format Format string (printf-style)
     * @param args Arguments for the format string
     */
    template<typename FormatT, typename... Args>
    void log_with_location(LogLevel level, const char* file_path, uint32_t line, FormatT&& format, Args&&... args);

    /**
     * @brief Log a message with static-lifetime source path data from a LOG_* macro call site
     * @param level LogLevel of the message
     * @param location Static-lifetime source file path and file name from the macro call site
     * @param line Source line from the macro call site
     * @param format Format string (printf-style)
     * @param args Arguments for the format string
     */
    template<typename FormatT, typename... Args>
    void log_with_static_location(LogLevel level, StaticSourceLocation location, uint32_t line,
                                  FormatT&& format, Args&&... args);

    /**
     * @brief Log to one sink with static-lifetime source path data from a LOG_SINK_* call site
     * @param sink_index Index of the sink to log to; -1 broadcasts to every sink
     * @param level LogLevel of the message
     * @param location Static-lifetime source file path and file name from the macro call site
     * @param line Source line from the macro call site
     * @param format Format string (printf-style)
     * @param args Arguments for the format string
     */
    template<typename FormatT, typename... Args>
    void log_to_sink_with_static_location(int sink_index, LogLevel level, StaticSourceLocation location,
                                          uint32_t line, FormatT&& format, Args&&... args);

    /**
     * @brief Log a message to a specific sink by index
     * @param index Index of the sink to log to
     * @param level LogLevel of the message
     * @param format Format string (printf-style)
     * @param args Arguments for the format string
     */
    template<typename FormatT, typename... Args>
    void log_to_sink(int sink_index, LogLevel level, FormatT&& format, Args&&... args);

    /**
     * @brief Log a message to a specific sink by index with a source path and precomputed file name
     * @param index Index of the sink to log to
     * @param level LogLevel of the message
     * @param file_name Source file path; copied before the entry is queued when copy_file_name is true, and always in shared-memory mode
     * @param line Source line; copied before the entry is queued
     * @param copy_file_name Whether to copy the file name into the log entry (true) or store a pointer to it (false)
     * @param format Format string (printf-style)
     * @param args Arguments for the format string
     * @note Set copy_file_name to false only if the file name is guaranteed to remain valid until the log entry is written to the sink. Otherwise, set it to true to copy the file name into the log entry.
     */
    template<typename FormatT, typename... Args>
    void log_to_sink_with_location(int sink_index, LogLevel level, const char* file_name, uint32_t line,
                                   bool copy_file_name, FormatT&& format, Args&&... args);

    /**
     * @brief Shutdown the logger and flush all pending log entries
     * @param clear_sinks Clear sink list
     */
    void shutdown(bool clear_sinks = true);

    /**
     * @brief Block until all log entries queued before this call have been
     * written to all sinks. Unlike shutdown(), it leaves the logger running, so
     * logging can continue normally after flush() returns.
     *
     * Primary use case: call flush() before unloading a shared library whose
     * string literals are referenced by queued log entries. Because LOG_* with
     * string literals stores a raw pointer into the caller's code segment,
     * unloading the library while entries are still queued would leave dangling
     * pointers that the writer thread would later dereference.
     *
     * Does nothing if the logger has not been initialized.
     */
    void flush();

    /**
     * @brief Claim the calling thread's ring now rather than on its first log call
     * @return Whether the thread has a ring: false when thread rings are off, the
     *         logger is not running, or every ring is taken
     *
     * The first log call on a thread allocates its ring (LogConfig::thread_ring_size),
     * and the ring's pages are then faulted in as it fills. This claims the ring
     * and faults in every page now, keeping both off a latency-sensitive path.
     * Works whatever the log level, unlike a warm-up call. Needed once per thread
     * per init(); init() does it for its own thread.
     */
    bool prepare_thread() noexcept;

    /**
     * @brief Reset the logger to uninitialized state
     * Note: this is meant mainly for tests.
     */
    void reset();

    /**
     * @brief Redirect Logger::instance() to an external Logger.
     *
     * Because slick-logger is header-only, every shared library (.dll/.so) and
     * the host executable each compile in their own copy of Logger::instance().
     * Call this from a shared library's init function to make all LOG_* macros
     * in that library route to the host's logger instead of the library-local one.
     * Pass nullptr to restore the library-local singleton.
     *
     * Thread-safety: uses atomic store/load with acquire-release ordering, so
     * all initialization of the target logger is visible before any LOG_* call
     * after set_instance() returns.
     */
    static void set_instance(Logger* logger) noexcept;
    static void clear_instance_override() noexcept;

private:
    Logger() = default;
    ~Logger();

    /// Construct a sink, add it and return it, for the add_*_sink() calls that return one.
    template<typename SinkT, typename... CtorArgs>
    std::shared_ptr<SinkT> emplace_sink(CtorArgs&&... args);

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    Logger(Logger&&) = delete;
    Logger& operator=(Logger&&) = delete;

    /// Outcome of a single writer-thread step, see drain_pending().
    enum class DrainResult : uint8_t {
        Wrote,           // entries were handed to the sinks
        Idle,            // nothing available and the read cursor has caught up
        WaitingOnStall,  // a slot ahead of us is reserved but still unpublished
        SkippedStalled,  // that slot was abandoned after stalled_entry_timeout_ms
        Polling          // thread rings: a busy ring is inside its poll interval
    };

    void start();
    void writer_thread_func();
    /// Perform one read/dispatch step, including stalled-slot recovery.
    /// Shared by the running loop and the shutdown drain so the two cannot diverge.
    DrainResult drain_pending();
    /// Copy the entry read from reservation @p index out of its slot into
    /// @p copy, with shared-memory references resolved. False if a producer
    /// may have rewritten the slot during the copy, which then must not be used.
    bool snapshot_entry(LogEntry& copy, const LogEntry& slot, uint64_t index);
    void dispatch_entry(const LogEntry& entry);

    /// log_to_sink_with_location(), given @p file_name's length, or 0 if unknown.
    template<typename FormatT, typename... Args>
    void log_at_location(int sink_index, LogLevel level, const char* file_name, uint32_t file_length, uint32_t line,
                         bool copy_file_name, FormatT&& format, Args&&... args);

    // ---- Per-thread rings (LogConfig::thread_rings) ----

    void configure_thread_rings(const LogConfig& config) noexcept;
    /// Build the registry for start(). Throws only on allocation failure. Returns
    /// why a producer process has no rings this run, or empty.
    std::string create_thread_rings();
    /// Log through the calling thread's ring, spilling to the shared queue while
    /// it is full. False when the thread has no ring this run, which sends the
    /// call down the shared path. @p InShm: a SharedProducer, whose records
    /// another process reads, so they must not point into this one.
    template<bool InShm, typename FormatT, typename... Args>
    bool log_to_thread_ring(int sink_index, LogLevel level, const char* file_name, uint32_t file_length,
                            uint32_t line, bool copy_file_name, uint64_t timestamp, FormatT&& format,
                            Args&&... args);
    /// log_to_thread_ring<true>, out of line, so Local mode's inlined path does not grow.
    /// @p packed holds the format, then the arguments.
    template<typename Packed>
    bool log_to_shared_thread_ring(int sink_index, LogLevel level, const char* file_name, uint32_t file_length,
                                   uint32_t line, bool copy_file_name, uint64_t timestamp, const Packed& packed);
    /// The calling thread's ring, claiming one if it has none in this run.
    detail::producer_ring* attach_thread_ring(detail::thread_ring_tls& tls) noexcept;
    /// The calling thread's registry slot, claiming one if it holds none, or
    /// kNoSlot when the registry is full.
    static constexpr uint32_t kNoSlot = UINT32_MAX;
    /// While spilling, a thread checks whether it may return to its ring this
    /// often: the writer's cursor it reads is on a line the writer keeps moving.
    static constexpr uint32_t kSpillCheckCalls = 64;
    uint32_t claim_thread_ring(uint64_t generation) noexcept;
    /// Record that thread @p owner logs through the shared rings this run. Returns kNoSlot.
    uint32_t fall_back(uint64_t owner) noexcept;
    /// Finish a claim of slot @p index: exit hook, new ticket, Active.
    uint32_t activate_slot(uint32_t index, uint64_t generation, bool new_owner) noexcept;
    /// Whether @p tls still describes this thread's ring in this run.
    bool thread_ring_current(const detail::thread_ring_tls& tls) const noexcept;
    /// Reserve a shared-queue slot, announcing it first in Local mode (see
    /// entry_page_cursor_). Shared by the shared path and thread-ring spills.
    LogEntry& reserve_shared_entry(uint64_t& index, bool use_offsets) noexcept;
    /// Open a spill: what the thread's spilled entries wait for in its ring.
    void begin_spill(detail::thread_ring_slot& slot, detail::producer_ring& ring) noexcept;
    /// Before a ring record's strings go to the shared string ring: raise the
    /// ring's mark to @p end and tell the writer. See advance_string_frontier().
    void mark_shared_strings(detail::producer_ring& ring, uint64_t end) noexcept;
    /// Merge step over every ring and the shared queue: dispatch a run of entries
    /// from the source with the oldest head.
    DrainResult drain_sources();
    /// Peek the next record of @p view into its head. False if it has none now.
    /// @p slot is the local registry slot, null for a producer process's ring.
    /// @p urgent skips the poll interval: a spilled entry is waiting on this ring.
    bool load_ring_head(detail::ring_view& view, detail::thread_ring_slot* slot, bool urgent, int64_t& now_ns,
                        bool& polling);
    void dispatch_ring_head(detail::ring_view& view);
    /// Read the shared queue's next entry into shared_head_. False if there is none.
    bool load_shared_head();
    /// For a spilled head: find the ring it waits for, and restore its pid.
    void resolve_spill();
    /// Collector: a stall in the shared queue while no head is held.
    DrainResult shared_queue_stall();
    /// Publish the shared queue's read cursor, to flush() and spilling producers.
    void publish_shared_cursor() noexcept;
    bool thread_rings_pending() const noexcept;
    /// Whether the held shared entry may go out: a spilled one waits until its
    /// thread's ring has been drained to where the spill began.
    bool shared_head_released() const noexcept;

    // ---- Thread rings in shared memory: the registry and producer segments ----

    /// Open (or create) the registry. A collector also takes the collector lease.
    void setup_registry(const LogConfig& config);
    /// Producer: claim a registry slot and build this process's ring segment.
    /// False, with @p why set, when the process logs through the shared rings instead.
    bool claim_registry_slot(std::string& why) noexcept;
    /// Producer: close the slot. Collector: detach every producer, drop the lease.
    void close_registry() noexcept;
    std::string producer_segment_name(uint32_t slot) const;
    /// Collector: attach new producers, detach drained closing or dead ones.
    /// @p initial applies LogConfig::collect_backlog to what it attaches.
    void scan_registry(bool initial);
    /// Collector, writer thread: scan when a producer announced a change, or
    /// every kRegistryScanMs for liveness.
    void poll_registry();
    enum class AttachResult : uint8_t {
        Attached,
        Unreadable, // no segment, another generation's, or one this build cannot read
        Retry       // failed for now (out of memory or handles), leaving the segment and its records
    };
    AttachResult attach_producer(uint32_t index, bool skip_backlog);
    /// Collector: attach every registered producer not attached yet, so flush()
    /// and the string frontier see one that registered since the last scan.
    void attach_new_producers() noexcept;
    void detach_producer(uint32_t index, bool free_slot);
    /// Unlink slot @p index's segment, then free the slot if it still holds @p control.
    void free_registry_slot(uint32_t index, uint64_t control) noexcept;
    static bool producer_drained(const detail::remote_producer& producer) noexcept;
    /// Point a producer process's record at this process's copy of its strings.
    void resolve_remote_record(LogEntry& entry, const detail::ring_view& view) const noexcept;
    /// Producer: whether a live collector holds the registry.
    bool collector_attached() const noexcept;
    /// Producer: wait until the collector has taken everything logged so far,
    /// up to @p limit (0: no limit), or until no collector is attached.
    void wait_for_collector(std::chrono::milliseconds limit);
    /// Collector, writer thread: whether flush request @p generation has seen
    /// every producer ring drained to where it stood when the request arrived.
    bool remote_flush_ready(uint64_t generation);
    /// Collector, writer thread: refresh the remote ring counters statistics read.
    void publish_remote_totals() noexcept;
    static constexpr int64_t kRegistryScanMs = 100;
    struct ring_totals {
        uint64_t produced = 0; // records published
        uint64_t consumed = 0; // records released by the writer
        uint64_t dropped = 0;  // RingFullPolicy::Drop
        uint32_t rings = 0;    // rings allocated
    };
    /// Totals over every ring, for statistics.
    ring_totals thread_ring_totals() const noexcept;

    /// Pass 1 of the thread-ring path: @p value as a finished LogArgument, a string
    /// still pointing at the caller's bytes. Returns the bytes it adds to the record.
    template<typename T>
    size_t stage_argument(LogArgument& arg, T&& value);
    static size_t stage_bytes(StringRef& ref, const char* data, size_t size, bool terminate) noexcept;
    /// SharedProducer: stage the file name and literal format a record would point at.
    static size_t stage_static_strings(StringRef& file, bool& copy_file, StringRef& format, uint8_t& flags) noexcept;
    /// Pass 2: copy a staged string to @p out and point @p ref at the copy.
    static void copy_staged(char*& out, StringRef& ref, bool terminate) noexcept;
    /// The header and @p arg_bytes of arguments, written straight into @p entry.
    void write_entry(LogEntry& entry, StringRef format, uint64_t timestamp, StringRef file, uint32_t thread_id,
                     uint32_t line, int sink_index, LogLevel level, uint8_t flags, uint8_t arg_count,
                     const LogArgument* args, size_t arg_bytes) const noexcept;
    /// Unpack @p fa into @p out (room for SLICK_LOGGER_MAX_ARGS) through
    /// @p put(LogArgument&, value). Returns the argument count. Handle arguments are
    /// rendered into @p rendered, which must outlive every view put() keeps.
    template<typename Put>
    static uint8_t unpack_format_args(LogArgument* out, std::format_args fa, detail::rendered_format_args& rendered,
                                      Put&& put);

    /// Drop every sink, resetting each one's index so handles the caller kept
    /// cannot address a slot a later add_sink() reuses. Shared by clear_sinks()
    /// and shutdown(), which must not diverge on this.
    void release_sinks();

    /// Flush every sink. Only ever called on the writer thread, which owns them.
    void flush_sinks();

    /// Release the writer thread if it is parked. Called from the enqueue path,
    /// so it costs a relaxed-order load and a predictable branch when the writer
    /// is already awake, which is the case whenever logging is ongoing.
    void wake_writer() noexcept;

    /// Release the writer thread whether or not it looks parked. Used by the rare
    /// paths, flush() and shutdown(), where missing a wake-up would stall the
    /// caller rather than merely delay an entry.
    void force_wake_writer() noexcept;

    /// Block until a producer publishes, a flush is requested, or the logger
    /// stops. Only called on the writer thread.
    void park_writer();

    /// Wait on a caller's thread until @p ready holds or the logger stops.
    /// Stays hot briefly, since a drain usually completes well inside that, then
    /// falls back to sleeping so a long wait does not pin a core. The
    /// predicate is re-checked every pass, so no wake-up can be missed and
    /// shutdown always ends the wait.
    template<typename Predicate>
    void wait_until_ready(Predicate ready);
    void set_source_location_options(bool enabled) noexcept;

    // ---- Statistics ----

    /// Sample tick, gauge accumulation and periodic reporting. The whole body of
    /// the statistics thread.
    void stats_thread_func();
    /// Accumulate one queue-depth sample into the interval's max/sum/count.
    void accumulate_stats_sample() noexcept;
    /// Build a full sample from the queue cursors and the accumulators.
    LogStats sample_stats() noexcept;
    /// Fold one drained batch into the string frontier. Writer thread only; see
    /// the cursor-pair rule documented at stats_string_frontier_.
    void advance_string_frontier() noexcept;
    /// Turn the writer-published frontier into an in-flight span. Returns false
    /// only when there is no string ring to measure, leaving @p stats untouched.
    bool sample_string_occupancy(LogStats& stats) noexcept;
    /// Publish @p stats for stats_snapshot() readers. Statistics thread only.
    void publish_stats(const LogStats& stats) noexcept;
    /// Open the CSV and write its header. Throws if the file cannot be created.
    void open_stats_csv();
    void write_stats_row(const LogStats& stats);
    void write_stats_header();
    /// Roll the CSV to "<stem>.1.csv" and reopen it empty.
    void roll_stats_csv();


    // Helper function to round up to next power of 2
    static size_t round_up_to_power_of_2(size_t value) noexcept;

    /// LogConfig::string_items_per_slot as slick-queue accepts it: a power of 2,
    /// at least 1 and no larger than the (already power-of-2) string ring.
    static uint32_t normalize_items_per_slot(size_t requested, size_t string_buffer_size) noexcept;

    /// Build the in-process entry and string rings. Sizes must be powers of 2.
    void create_local_queues(size_t log_queue_size, size_t string_buffer_size, size_t string_items_per_slot);

    template<typename T>
    void enqueue_argument(LogArgument& arg, T&& value);

    /// Unpack @p fa into @p out, which has room for SLICK_LOGGER_MAX_ARGS, and
    /// return how many arguments it held.
    uint8_t enqueue_format_args(LogArgument* out, std::format_args fa);

    /// Copy bytes into the string ring, optionally NUL-terminating them.
    /// Truncates at kMaxPayloadBytes; shared by the string and binary paths.
    StringRef store_bytes_in_queue(const char* data, size_t size, bool terminate);
    StringRef store_string_in_queue(std::string_view str);
    StringRef store_binary_in_queue(BinaryView payload);

    // ---- Multi-process helpers ----

    /// Create the shared-memory backed queues and cache the per-entry stamp
    /// (pid, tag, kEntryOffsets) for the requested role.
    void setup_shared_queues(const LogConfig& config, uint32_t queue_size, uint32_t string_buffer_size,
                             uint32_t string_items_per_slot);

    /// Validate a segment name and throw a descriptive error when it is unusable.
    static void validate_shared_memory_name(const std::string& name);

    /// Bytes of `tag` that fit the inline per-entry tag, without splitting a
    /// multi-byte UTF-8 sequence.
    static size_t truncated_tag_length(std::string_view tag) noexcept;

    using logger_queue_traits = detail::logger_queue_traits;

    /// Attach to an existing segment when one is there, otherwise create it.
    /// This is what makes producer and collector startup order irrelevant, and it
    /// lets a producer inherit the collector's sizing when the collector went first.
    template<typename T>
    static std::unique_ptr<slick::queue<T, logger_queue_traits>> open_shared_queue(const std::string& name, uint32_t size,
                                                                                   uint32_t items_per_slot = 1);

    /// Turn an entry's ring indices back into addresses valid in this process.
    void rebase_entry(LogEntry& entry) const noexcept;

    std::unique_ptr<slick::queue<LogEntry, logger_queue_traits>> log_queue_;
    std::unique_ptr<slick::queue<char, logger_queue_traits>> string_queue_;
    std::vector<std::shared_ptr<ISink>> sinks_;
    std::filesystem::path log_file_;
    std::thread writer_thread_;
    std::atomic<bool> running_{false};
    /// How far the writer thread has claimed into the queue. Written only by the
    /// writer thread but read by callers of flush(), so it has to be atomic even
    /// though nothing synchronises through it: relaxed is enough because it
    /// carries no data, only progress. The ordering that makes flush() a real
    /// guarantee is the flush_request_/flush_done_ handshake below.
    ///
    /// On a cache line of its own, as is flush_request_ after it: the writer stores
    /// this after every entry, and sharing a line with running_, writer_parked_ or
    /// log_level_ (which every log call reads) would cost each call a cache miss.
    alignas(64) std::atomic<uint64_t> read_index_{0};
    /// Sink flushing is owned by the writer thread, so flush() cannot touch the
    /// sinks directly without racing it. A caller bumps flush_request_ and waits
    /// for the writer thread to publish the same generation in flush_done_.
    alignas(64) std::atomic<uint64_t> flush_request_{0};
    std::atomic<uint64_t> flush_done_{0};
    /// Set while the writer thread is blocked in wake_token_.wait(). Producers
    /// read it after publishing and only pay for a wake-up when one is needed.
    /// Both the store here and the load in wake_writer() are seq_cst: the writer
    /// re-checks for work *after* announcing itself and the producer checks this
    /// flag *after* publishing, so the two orderings must not be reordered past
    /// each other or a wake-up could be lost.
    std::atomic<bool> writer_parked_{false};
    /// Bumped to release the parked writer thread. The value must change, not
    /// merely be notified: atomic::wait re-blocks if the value still compares
    /// equal to the one it was given.
    std::atomic<uint32_t> wake_token_{0};
    std::atomic<LogLevel> log_level_{LogLevel::L_TRACE};
    static constexpr uint8_t kSourceLocationEnabled = 0x01;
    std::atomic<uint8_t> source_location_options_{kSourceLocationEnabled};
    // Thread rings, read on every call. ring_generation_ changes per run, so a
    // thread's ring from an earlier run is never reused; it never goes back to 0.
    bool thread_rings_ = false;
    bool local_rings_ = false;         // thread_rings_ in Local mode: the one test on the logging path
    bool ring_fence_ = true;           // producers fence before checking writer_parked_
    bool ring_full_drops_ = false;     // RingFullPolicy::Drop
    bool ring_in_shm_ = false;         // SharedProducer: literal formats and file names are copied too
    uint32_t thread_ring_max_payload_ = 0;
    std::atomic<uint64_t> ring_generation_{1};
    // Spills only. Local: route = slot, progress = read_index_. SharedProducer: the
    // route also names the registry slot, and progress is the collector's cursor.
    uint32_t spill_route_base_ = 0;
    uint32_t spill_route_shift_ = 0;
    const std::atomic<uint64_t>* spill_progress_ = &read_index_;
    /// Bumped by a producer that raised a ring's shared-strings mark (rare): the
    /// writer scans the marks only when it moved. In shared memory, the registry's.
    std::atomic<uint64_t>* string_epoch_ = &ring_string_epoch_;
    std::unordered_map<std::string_view, int> sinkname_index_map_;
    /// Layout handed to sinks that have none of their own, including sinks added
    /// after set_pattern(). Null means the built-in layout. The one compiled copy
    /// every inheriting sink renders through, and the only record of the default:
    /// pattern() reads its text back out of it.
    const PatternFormatter* default_pattern_ = nullptr;
    /// Owns the formatters default_pattern_ points at. Shared with every sink
    /// that inherits one, so the store outlives this logger if a sink does.
    std::shared_ptr<detail::pattern_store> pattern_store_ =
        std::make_shared<detail::pattern_store>();
    /// The only timestamper state a logging thread touches: a raw pointer into
    /// timestamper_, or null for the system_clock default. See current_timestamp().
    std::atomic<ITimestamper*> active_timestamper_{nullptr};
    /// Owns what active_timestamper_ points at. Control-plane only.
    std::shared_ptr<ITimestamper> timestamper_;
    /// Every timestamper replaced since the last reset(). A logging thread may
    /// have loaded the old pointer just before a swap and still be inside its
    /// now(), and nothing tells the swapping thread when it is done. So, as with
    /// pattern_store_, nothing handed out is freed while the logger may use it.
    /// Swaps are rare, so this stays tiny.
    std::vector<std::shared_ptr<ITimestamper>> retired_timestampers_;

    /// How far producers have got through the entry ring, in pages of
    /// 2^entry_page_shift_ slots: the first producer into a page raises it before
    /// writing there. snapshot_entry() tests a copy against this rather than the
    /// queue's reservation cursor, which every producer writes on every call: read
    /// once per entry, that line would move to the writer thread and back on every
    /// log call. This one changes once a page, so both sides almost always find it
    /// in cache. Local mode only; in shared mode the producers are other processes.
    struct alignas(64) PageCursor {
        std::atomic<uint64_t> page{0};
    };
    PageCursor entry_page_cursor_;

    // ---- Thread rings: registry and writer state; inert unless thread_rings_ ----
    size_t thread_ring_size_ = 0;
    uint32_t max_thread_rings_ = 0;
    int64_t ring_poll_interval_ns_ = 0;
    std::unique_ptr<detail::thread_ring_slot[]> ring_slots_;
    /// Threads sent to the shared rings this run; push-only, freed by shutdown().
    std::atomic<detail::ring_fallback*> ring_fallbacks_{nullptr};
    /// Slots ever claimed this run; the writer, flush() and statistics scan these.
    alignas(64) std::atomic<uint32_t> ring_slots_used_{0};
    // Writer thread only. On lines of their own: the writer stores these for every
    // shared-queue entry, and sharing a line with the stamp below (read on every
    // log call) cost each call a cache miss.
    std::unique_ptr<detail::ring_view[]> ring_views_;
    alignas(64) LogEntry shared_head_{}; // the shared queue's next entry, held for the merge
    bool shared_head_ready_ = false;
    uint64_t shared_cursor_ = 0; // read cursor past shared_head_; read_index_ lags until it is dispatched
    // The route snapshot_entry() took out of a producer process's spill.
    uint32_t spilled_route_ = 0;
    // A spilled shared_head_'s ring, and the view reading it.
    const detail::producer_ring* shared_gate_ring_ = nullptr;
    const detail::ring_view* shared_gate_view_ = nullptr;

    // ---- Thread rings in shared memory; inert unless registry_ ----
    slick::shm::shared_memory registry_shm_;
    detail::shm_registry* registry_ = nullptr;
    // Producer: its segment and registry slot.
    slick::shm::shared_memory ring_shm_;
    uint32_t registry_slot_ = kNoSlot;
    uint32_t registry_generation_ = 0;
    // Collector: its lease, and one view per registry slot. Writer thread only once running.
    uint64_t collector_lease_ = 0;
    bool registry_backlog_ = true;
    std::unique_ptr<detail::remote_producer[]> remote_;
    std::vector<detail::ring_view*> remote_views_; // every attached producer ring, for the merge
    uint64_t registry_changes_seen_ = 0;
    int64_t next_registry_scan_ns_ = 0;
    struct flush_target {
        uint32_t producer;
        uint32_t generation;
        uint32_t ring;
        uint64_t written;
    };
    std::vector<flush_target> remote_flush_targets_;
    uint64_t remote_flush_generation_ = 0;
    // Remote ring counters for statistics, published by the writer.
    std::atomic<uint64_t> remote_produced_{0};
    std::atomic<uint64_t> remote_consumed_{0};
    std::atomic<uint64_t> remote_dropped_{0};
    std::atomic<uint32_t> remote_rings_{0};
    alignas(64) std::atomic<uint64_t> ring_string_epoch_{0};
    // Counters of producers already detached, so the totals never go backwards.
    uint64_t remote_retired_produced_ = 0;
    uint64_t remote_retired_consumed_ = 0;
    uint64_t remote_retired_dropped_ = 0;

    // ---- Multi-process state; all inert while mode_ is Local ----
    alignas(64) QueueMode mode_ = QueueMode::Local;
    // Cached per-entry stamp, applied on the caller thread by log_to_sink_with_location.
    // Holding these as members keeps the hot path to a load plus a fixed-size copy.
    uint8_t entry_flags_ = 0;
    // log2 of the slots per entry_page_cursor_ page, fixed when the queue is built.
    uint32_t entry_page_shift_ = 0;
    uint32_t pid_ = 0;
    char tag_[SLICK_LOGGER_TAG_SIZE] = {};
    std::string shm_name_;
    bool collect_backlog_ = true;
    uint32_t stalled_entry_timeout_ms_ = 0;
    // ---- Statistics state; all inert unless stats_enabled_ ----

    // A line of its own too: the writer and the statistics thread write this block.
    alignas(64) std::thread stats_thread_;
    /// The published sample, immutable once stored. The statistics thread swaps in
    /// a fresh one per report and readers only ever see a completed object, so
    /// stats_snapshot() involves no data race; see publish_stats(). Held through
    /// detail::atomic_shared_ptr because libc++ has no std::atomic<std::shared_ptr>.
    detail::atomic_shared_ptr<const LogStats> stats_latest_;
    /// Position just past the last string the writer thread has finished with, so
    /// everything from here to the write cursor is still outstanding. Published by
    /// the writer thread because only it holds entries that read() has already
    /// confirmed published; the statistics thread must never read the entry ring
    /// itself, where a reserved-but-unfilled slot would give it torn data. Relaxed
    /// both ways: it carries a position and orders nothing else.
    std::atomic<uint64_t> stats_string_frontier_{0};
    // The cursor pair the frontier is promoted from, and the rule behind it.
    //
    // A producer reserves its string bytes before it reserves an entry slot, so
    // string order and slot order are two independent races and neither implies
    // the other. Taking the frontier from the string of whichever entry the
    // writer happened to drain last is therefore unsound: a producer holding
    // earlier string bytes can take a later slot, and the frontier sails past
    // bytes still in use, reporting an idle ring while the ring is not.
    //
    // So the frontier is never read out of an entry at all. The writer instead
    // snapshots the entry reservation cursor and then the string reservation
    // cursor, and promotes the string half only once its read cursor has passed
    // the entry half. At that moment every slot taken before the snapshot has
    // been drained, and every one of those strings was reserved before the
    // snapshot too, so the whole string ring below it is provably free, whatever
    // order the producers published in. Between promotions the frontier simply
    // stays put, which is the conservative direction: the span grows and the
    // gauge reads fuller, which is what a stalled writer means. A thread ring's
    // record with strings here announces them first; see advance_string_frontier().
    //
    // The one window it cannot see is a producer that has reserved string bytes
    // and not yet taken a slot: it is invisible in both orderings, so a producer
    // preempted there still hides its bytes until it publishes. Closing that
    // needs the producer to announce the reservation, which is not worth what it
    // would cost the logging path.
    //
    // Writer thread only. Relaxed everywhere: these carry positions and order
    // nothing else.
    uint64_t stats_gen_entry_ = 0;
    uint64_t stats_gen_string_ = 0;
    bool stats_gen_open_ = false;
    // Thread rings with records holding strings in the string ring, and how far
    // each must drain; rescanned when *string_epoch_ moves past stats_seen_epoch_.
    std::vector<std::pair<const detail::producer_ring*, uint64_t>> stats_gen_rings_;
    uint64_t stats_seen_epoch_ = UINT64_MAX;
    // Configuration, written by init() before the thread starts and read only by
    // it afterwards, so it needs no synchronization.
    bool stats_enabled_ = false;
    uint32_t stats_interval_ms_ = 0;
    uint32_t stats_sample_interval_ms_ = 0;
    size_t stats_max_file_size_ = 0;
    std::filesystem::path stats_file_;
    // Everything below is touched only by the statistics thread, between the
    // point start() spawns it and the point shutdown() joins it.
    uint64_t stats_depth_max_ = 0;
    uint64_t stats_depth_sum_ = 0;
    uint32_t stats_sample_count_ = 0;
    uint64_t stats_string_inflight_max_ = 0;
    /// Last in-flight span any tick in this interval resolved, and whether one
    /// did. A row with neither reports unknown rather than a misleading zero.
    uint64_t stats_string_last_ = 0;
    bool stats_string_seen_ = false;
    // Buffer before stream, so ~ofstream never flushes from a freed buffer.
    std::vector<char> stats_stream_buffer_;
    std::ofstream stats_stream_;
    size_t stats_bytes_written_ = 0;
    /// Cumulative counters as of the previous report, for the rate deltas.
    LogStats stats_previous_{};
    bool stats_has_previous_ = false;
    std::chrono::steady_clock::time_point stats_last_report_{};
    /// Whether a CSV write has already failed, so the diagnostic is printed once
    /// rather than on every interval.
    bool stats_write_failed_ = false;
    // The writer thread's copy of the entry it is dispatching: sinks are handed
    // this, never the ring slot, which a producer can rewrite at any moment (see
    // snapshot_entry()). Owned by that thread alone, so no synchronization is needed.
    LogEntry entry_scratch_{};
    // Entries snapshot_entry() discarded because a producer rewrote their slot
    // mid-copy. Written by the writer thread alone, read by the statistics thread,
    // and only counted where kLossDetectionEnabled, like the queue's own count.
    std::atomic<uint64_t> torn_entry_count_{0};
    // The dispatched entry's message, formatted once for all sinks. Writer thread
    // only; its buffer is reused across entries. See detail::dispatch_message.
    detail::dispatch_message dispatch_message_;
    // When the writer thread first noticed an unpublished slot blocking progress.
    // Writer-thread-only, like entry_scratch_.
    std::chrono::steady_clock::time_point stalled_since_{};

    // The logger instance local to this shared library / executable.
    // override_instance_ points here by default.
    static Logger instance_;
    // Points to the active Logger for this shared library / executable.
    // Defaults to &instance_. Call set_instance() to redirect to an external
    // logger (e.g. the host application's logger when loaded as a plugin).
    static std::atomic<Logger*> override_instance_;
};



// ------------------------------ Implementation (header-only library) ------------------------------


inline bool ISink::should_log(const Logger& logger, LogLevel level) const noexcept {
    // Cheapest checks first; the logger's own check ends in an atomic load.
    return index_ >= 0
        && level >= min_level_.load(std::memory_order_relaxed)
        && logger.should_log(level);
}

inline bool ISink::should_log(LogLevel level) const noexcept {
    return should_log(Logger::instance(), level);
}

template<typename FormatT, typename... Args>
inline void ISink::log(LogLevel level, FormatT&& format, Args&&... args) {
    // Resolve the logger once and use it for both the check and the call: two
    // Logger::instance() calls would be two atomic loads, and a set_instance()
    // landing between them would test one logger and log to another.
    auto& logger = Logger::instance();
    // Same predicate the LOG_SINK_* macros use. Two reasons to check it here:
    // below-threshold entries then cost neither a queue slot nor a string-ring
    // copy, and a sink that is not attached to a logger has index -1, which
    // log_to_sink() would read as "broadcast to every sink". The arguments were
    // already evaluated by the caller; use the macros to avoid that too.
    if (!should_log(logger, level)) {
        return;
    }
    logger.log_to_sink(index_, level, std::forward<FormatT>(format), std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void ISink::log_trace(FormatT&& format, Args&&... args) {
    log(LogLevel::L_TRACE, std::forward<FormatT>(format), std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void ISink::log_debug(FormatT&& format, Args&&... args) {
    log(LogLevel::L_DEBUG, std::forward<FormatT>(format), std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void ISink::log_info(FormatT&& format, Args&&... args) {
    log(LogLevel::L_INFO, std::forward<FormatT>(format), std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void ISink::log_warn(FormatT&& format, Args&&... args) {
    log(LogLevel::L_WARN, std::forward<FormatT>(format), std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void ISink::log_error(FormatT&& format, Args&&... args) {
    log(LogLevel::L_ERROR, std::forward<FormatT>(format), std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void ISink::log_fatal(FormatT&& format, Args&&... args) {
    log(LogLevel::L_FATAL, std::forward<FormatT>(format), std::forward<Args>(args)...);
}

/**
 * @brief View a resolved StringRef, preferring the stored length over a strlen scan
 * @note Only valid on entries whose references have been resolved to addresses,
 *       which is always the case by the time a sink sees them.
 */
inline std::string_view view_string_ref(StringRef ref) noexcept {
    if (!ref.ptr) {
        return {};
    }
    return ref.length ? std::string_view{ref.ptr, ref.length} : std::string_view{ref.ptr};
}

/**
 * @brief View the payload of an ArgType::BLOB argument
 * @note Unlike view_string_ref, the stored length is authoritative and a length
 *       of 0 means an empty payload. Binary payloads can contain NUL bytes, so
 *       the strlen fallback that view_string_ref uses would read past the end.
 */
inline std::span<const std::byte> view_binary(StringRef ref) noexcept {
    if (!ref.ptr || !ref.length) {
        return {};
    }
    return {reinterpret_cast<const std::byte*>(ref.ptr), ref.length};
}

/**
 * @brief Render a binary payload as hex text for the text sinks
 * @param format_spec The full "{...}" spec from the format string
 * @param ref The payload
 *
 * Supported spec flags: 'X' for uppercase hex (lowercase by default) and a
 * ".N" precision capping how many bytes are rendered. The default cap keeps a
 * 64KB payload from turning into a 128KB console line; when it bites, the byte
 * count of the whole payload is appended.
 */
inline void append_binary_arg(std::string& out, std::string_view format_spec, StringRef ref) {
    constexpr size_t kDefaultPreviewBytes = 64;
    static constexpr char kLower[] = "0123456789abcdef";
    static constexpr char kUpper[] = "0123456789ABCDEF";

    const auto bytes = view_binary(ref);
    const char* digits = format_spec.find('X') != std::string_view::npos ? kUpper : kLower;

    size_t preview = kDefaultPreviewBytes;
    if (const auto dot = format_spec.find('.'); dot != std::string_view::npos) {
        preview = 0;
        for (size_t i = dot + 1; i < format_spec.size() && format_spec[i] >= '0' && format_spec[i] <= '9'; ++i) {
            preview = preview * 10 + static_cast<size_t>(format_spec[i] - '0');
        }
    }

    const size_t shown = std::min(preview, bytes.size());
    // Written straight into the caller's buffer: a temporary string here would be
    // an allocation and a copy of a few hundred bytes per binary argument.
    out.reserve(out.size() + shown * 2 + 24);
    for (size_t i = 0; i < shown; ++i) {
        const auto byte = static_cast<unsigned char>(bytes[i]);
        out += digits[byte >> 4];
        out += digits[byte & 0x0F];
    }
    if (shown < bytes.size()) {
        out += "...(";
        out += std::to_string(bytes.size());
        out += " bytes)";
    }
}

/// Convenience wrapper around append_binary_arg for callers that want a string.
inline std::string format_binary_arg(std::string_view format_spec, StringRef ref) {
    std::string result;
    append_binary_arg(result, format_spec, ref);
    return result;
}

/**
 * @brief Presentation type of a "{...}" spec, or '\0' if it has none
 *
 * The presentation type is the single character just before the closing brace,
 * and can only appear after a ':'. A trailing width or precision digit
 * ("{:5}") is not a type, and neither is the last character of a fill/align
 * pair ("{:x<5}"), so only the recognized type letters are reported. Only the
 * types that matter to a character argument are listed.
 */
inline char spec_presentation_type(std::string_view format_spec) noexcept {
    // The shortest spec carrying a type is "{:d}".
    if (format_spec.size() < 4 || format_spec.find(':') == std::string_view::npos) {
        return '\0';
    }
    const char type = format_spec[format_spec.size() - 2];
    switch (type) {
        case 'b': case 'B': case 'c': case 'd': case 'o': case 'x': case 'X':
            return type;
        default:
            return '\0';
    }
}

/**
 * @brief Encode one Unicode code point as UTF-8
 * @return Number of bytes written to @p out, or 0 if @p code_point is not a
 *         Unicode scalar value: an unpaired UTF-16 surrogate (what a lone
 *         wchar_t holding half a surrogate pair looks like on Windows) or a
 *         value beyond U+10FFFF. Those have no character to encode.
 */
inline size_t encode_utf8(uint32_t code_point, char (&out)[4]) noexcept {
    if (code_point < 0x80) {
        out[0] = static_cast<char>(code_point);
        return 1;
    }
    if (code_point < 0x800) {
        out[0] = static_cast<char>(0xC0 | (code_point >> 6));
        out[1] = static_cast<char>(0x80 | (code_point & 0x3F));
        return 2;
    }
    if (code_point < 0x10000) {
        if (code_point >= 0xD800 && code_point <= 0xDFFF) {
            return 0;
        }
        out[0] = static_cast<char>(0xE0 | (code_point >> 12));
        out[1] = static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        out[2] = static_cast<char>(0x80 | (code_point & 0x3F));
        return 3;
    }
    if (code_point <= 0x10FFFF) {
        out[0] = static_cast<char>(0xF0 | (code_point >> 18));
        out[1] = static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
        out[2] = static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        out[3] = static_cast<char>(0x80 | (code_point & 0x3F));
        return 4;
    }
    return 0;
}

/**
 * @brief Narrow a signed argument used as a dynamic width or precision
 * @throws std::format_error if it is negative
 */
template<typename T>
inline uint64_t checked_spec_value(T value) {
    if (value < 0) {
        throw std::format_error("dynamic width or precision must not be negative");
    }
    return static_cast<uint64_t>(value);
}

/**
 * @brief Value of a log argument named by a nested width/precision field
 *
 * Only the integer types can serve as one, which is the rule std::format
 * applies to a nested field. Anything else is a format error rather than a
 * silently dropped spec: a column that quietly loses its alignment gives the
 * reader nothing to go on.
 *
 * @note The union member is read by value. These members are packed and may be
 *       misaligned, so a reference must never be bound to one; see
 *       append_one_arg.
 * @throws std::format_error if the argument cannot serve as a width/precision
 */
inline uint64_t dynamic_spec_value(const LogArgument& arg) {
    switch (arg.type) {
        case ArgType::INT8_T:   return checked_spec_value(arg.value.i8);
        case ArgType::INT16_T:  return checked_spec_value(arg.value.i16);
        case ArgType::INT32_T:  return checked_spec_value(arg.value.i32);
        case ArgType::INT64_T:  return checked_spec_value(arg.value.i64);
        case ArgType::UINT8_T:  return arg.value.u8;
        case ArgType::UINT16_T: return arg.value.u16;
        case ArgType::UINT32_T: return arg.value.u32;
        case ArgType::UINT64_T: return arg.value.u64;
        default:
            throw std::format_error("dynamic width or precision must be an integer argument");
    }
}

/**
 * @brief Append a single log argument, formatted against one "{...}" spec
 * @note The value is taken by value on purpose. LogEntry and LogArgument are
 *       "#pragma pack(1)", so their members can sit at misaligned addresses,
 *       and std::make_format_args binds a reference to whatever it is handed.
 *       Binding that reference directly to a packed member is undefined
 *       behavior, which UBSan reports as "reference binding to misaligned
 *       address".
 *       Reading a packed member into a by-value parameter is well defined, and
 *       the parameter itself is always suitably aligned.
 */
template<typename T>
inline void append_one_arg(std::string& out, std::string_view format_spec, T value) {
    std::vformat_to(std::back_inserter(out), format_spec, std::make_format_args(value));
}

/**
 * @brief Append one log argument, formatted against a single-argument "{...}" spec
 * @throws std::format_error if the spec does not suit the argument
 */
inline void append_log_argument(std::string& out, std::string_view format_spec, const LogArgument& arg) {
    // Every case passes the union member by value through append_one_arg:
    // these members are packed and may be misaligned, so a reference must
    // never be bound directly to one. See append_one_arg.
    switch (arg.type) {
        case ArgType::BOOL:
            append_one_arg(out, format_spec, arg.value.b);
            break;
        case ArgType::CHAR:
            append_one_arg(out, format_spec, arg.value.c);
            break;
        case ArgType::U_CHAR:
            append_one_arg(out, format_spec, arg.value.uc);
            break;
        case ArgType::WCHAR: {
            // std::format has no wchar_t formatter in a narrow (char)
            // context on any supported standard library, so a wchar_t
            // cannot go through append_one_arg directly. Reproduce what
            // std::format does for char instead: render it as text by
            // default and as a number under a b/B/d/o/x/X presentation
            // type. Dispatching on the spec rather than on the value
            // keeps "{}" and "{:5}" producing the same kind of output
            // (and the same default alignment) for every code point,
            // instead of silently switching to a number above U+007F.
            //
            // wchar_t is signed on Linux and macOS, so go through the
            // unsigned type first: a negative value is a code unit, not
            // a number to sign-extend into a huge unsigned one.
            const auto code_point = static_cast<uint32_t>(
                static_cast<std::make_unsigned_t<wchar_t>>(arg.value.wc));

            std::string_view spec{format_spec};
            std::string char_spec;
            bool as_number = false;
            switch (spec_presentation_type(format_spec)) {
                case 'b': case 'B': case 'd': case 'o': case 'x': case 'X':
                    as_number = true;
                    break;
                case 'c':
                    // "render as a character" is already the default
                    // here, and std::format's string formatter would
                    // reject the 'c', so drop it.
                    char_spec.assign(format_spec, 0, format_spec.size() - 2);
                    char_spec += '}';
                    spec = char_spec;
                    break;
                default:
                    break;
            }

            char utf8[4];
            const size_t utf8_len = as_number ? 0 : encode_utf8(code_point, utf8);
            if (utf8_len > 0) {
                append_one_arg(out, spec, std::string_view{utf8, utf8_len});
            } else {
                // Either the spec asked for a number, or the value is
                // not a Unicode scalar value and has no character to
                // print, so fall back to the numeric code point.
                append_one_arg(out, spec, code_point);
            }
            break;
        }
        case ArgType::INT8_T:
            append_one_arg(out, format_spec, arg.value.i8);
            break;
        case ArgType::UINT8_T:
            append_one_arg(out, format_spec, arg.value.u8);
            break;
        case ArgType::INT16_T:
            append_one_arg(out, format_spec, arg.value.i16);
            break;
        case ArgType::UINT16_T:
            append_one_arg(out, format_spec, arg.value.u16);
            break;
        case ArgType::INT32_T:
            append_one_arg(out, format_spec, arg.value.i32);
            break;
        case ArgType::UINT32_T:
            append_one_arg(out, format_spec, arg.value.u32);
            break;
        case ArgType::INT64_T:
            append_one_arg(out, format_spec, arg.value.i64);
            break;
        case ArgType::UINT64_T:
            append_one_arg(out, format_spec, arg.value.u64);
            break;
        case ArgType::FLOAT:
            append_one_arg(out, format_spec, arg.value.f);
            break;
        case ArgType::DOUBLE:
            append_one_arg(out, format_spec, arg.value.d);
            break;
        case ArgType::PTR:
            append_one_arg(out, format_spec, arg.value.ptr);
            break;
        case ArgType::STRING_LITERAL:
            append_one_arg(out, format_spec, arg.value.literal_ptr);
            break;
        case ArgType::STRING_DYNAMIC:
            append_one_arg(out, format_spec, view_string_ref(arg.value.dynamic_str));
            break;
        case ArgType::BLOB:
            // Rendered here rather than through append_one_arg: std::format
            // has no formatter for raw bytes, and the spec flags a payload
            // accepts are its own.
            append_binary_arg(out, format_spec, arg.value.dynamic_str);
            break;
        default:
            out += "<UNKNOWN>";
            break;
    }
}

/**
 * @brief Append one log argument as a bare "{}" field renders it
 *
 * The same text std::format produces for "{}", written directly: integers in
 * decimal, floating point as the shortest round-trip std::to_chars form (which
 * is how std::format defines "{}"), pointers as 0x-prefixed lowercase hex,
 * text appended as it is. std::format has to parse a spec and dispatch through
 * type-erased arguments to reach the same result, and "{}" is by far the most
 * common field, so skipping it is most of what a line spends on its arguments.
 *
 * Anything whose rendering is not a plain conversion (an infinity or NaN, a
 * null string, a binary payload) goes through append_log_argument instead, so
 * the output never depends on which path was taken.
 */
inline void append_plain_argument(std::string& out, const LogArgument& arg) {
    char buf[32];  // a double's shortest form is at most 24 characters
    auto append_int = [&](auto value) {
        const std::to_chars_result result = std::to_chars(buf, buf + sizeof(buf), value);
        out.append(buf, result.ptr);
    };
    auto append_float = [&](auto value) {
        if (!std::isfinite(value)) {
            return false;
        }
        append_int(value);
        return true;
    };
    // Every union member is read by value: they are packed and may be
    // misaligned. See append_one_arg.
    switch (arg.type) {
        case ArgType::BOOL:
            out += arg.value.b ? std::string_view{"true"} : std::string_view{"false"};
            return;
        case ArgType::CHAR:
            out += arg.value.c;
            return;
        // unsigned char and int8_t are integer types to std::format, not characters.
        case ArgType::U_CHAR:   append_int(arg.value.uc); return;
        case ArgType::INT8_T:   append_int(arg.value.i8); return;
        case ArgType::UINT8_T:  append_int(arg.value.u8); return;
        case ArgType::INT16_T:  append_int(arg.value.i16); return;
        case ArgType::UINT16_T: append_int(arg.value.u16); return;
        case ArgType::INT32_T:  append_int(arg.value.i32); return;
        case ArgType::UINT32_T: append_int(arg.value.u32); return;
        case ArgType::INT64_T:  append_int(arg.value.i64); return;
        case ArgType::UINT64_T: append_int(arg.value.u64); return;
        case ArgType::FLOAT:
            if (append_float(arg.value.f)) {
                return;
            }
            break;
        case ArgType::DOUBLE:
            if (append_float(arg.value.d)) {
                return;
            }
            break;
        case ArgType::PTR: {
            const std::to_chars_result result = std::to_chars(
                buf, buf + sizeof(buf), reinterpret_cast<uintptr_t>(arg.value.ptr), 16);
            out += "0x";
            out.append(buf, result.ptr);
            return;
        }
        case ArgType::WCHAR: {
            // As append_log_argument renders it under "{}": the character,
            // UTF-8 encoded, or the code point if it is not a scalar value.
            const auto code_point = static_cast<uint32_t>(
                static_cast<std::make_unsigned_t<wchar_t>>(arg.value.wc));
            char utf8[4];
            const size_t utf8_len = encode_utf8(code_point, utf8);
            if (utf8_len > 0) {
                out.append(utf8, utf8_len);
            } else {
                append_int(code_point);
            }
            return;
        }
        case ArgType::STRING_LITERAL: {
            const char* const text = arg.value.literal_ptr;
            if (text) {
                out += text;
                return;
            }
            break;
        }
        case ArgType::STRING_DYNAMIC:
            out += view_string_ref(arg.value.dynamic_str);
            return;
        default:
            break;
    }
    append_log_argument(out, "{}", arg);
}

namespace detail {

/**
 * @brief One step of a parsed message format; see message_formats
 *
 * What a step's off/len address depends on its kind: the format text for a
 * literal, message_formats' spec text for an arg, and its spec pieces for a
 * nested one.
 */
struct format_op {
    enum class kind : uint8_t {
        literal,         ///< format text [off, off + len), braces already unescaped
        missing,         ///< the field names no argument: "<MISSING_ARG>"
        plain,           ///< args[index] under a bare "{}"; see append_plain_argument
        arg,             ///< args[index] against the ready-made spec [off, off + len)
        nested,          ///< args[index] against a spec built from pieces [off, off + len)
        nested_missing,  ///< a nested field names no argument: the pieces before it
                         ///< are still evaluated, as they may throw, then "<MISSING_ARG>"
        unmatched,       ///< a lone '}': the whole message is a format error
    };
    kind type;
    uint8_t index;  ///< the argument an arg/nested step formats
    uint32_t off;
    uint32_t len;
};

/// Part of a spec with nested fields: its text, then the value of argument
/// `nested` (kNoNested for the last piece, which closes the spec).
struct spec_piece {
    static constexpr uint8_t kNoNested = 0xFF;  // arg_count is a uint8_t, so no index reaches it
    uint32_t off;
    uint32_t len;
    uint8_t nested;
};

/**
 * @brief Message format strings, parsed once and replayed for every later line
 *
 * The format a LOG_* macro passes is a string literal: fixed text at a fixed
 * address, so its fields come out the same on every line. It is parsed the first
 * time it is seen, into ops ready to replay, and every later line goes straight
 * to formatting its arguments, with no brace scan and no spec rebuilt per field.
 *
 * Keyed by (address, length, argument count). The count is part of the key
 * because what the fields resolve to depends on it (which ones report
 * <MISSING_ARG>, and so how far the automatic index advances), and a literal
 * the compiler pools can arrive from two calls passing different counts.
 *
 * Only entries flagged kEntryStaticFormat are cached. Any other format lives in
 * the string ring, whose slots are reused, so its address says nothing about its
 * text; it is parsed into scratch space that is rewound once the line is done.
 *
 * A hit is still checked against a copy of the text. A literal's address is
 * fixed only while its module stays loaded: a plugin unloaded and a rebuilt one
 * loaded in its place can put different text at the same address. The compare
 * is a few dozen bytes against a line that costs hundreds of nanoseconds, and a
 * mismatch just parses the new text into the same slot.
 *
 * One per thread, so it needs no lock. In practice that is the writer thread; a
 * sink written to directly formats on the caller's thread, with that thread's
 * own cache.
 */
class message_formats {
public:
    static message_formats& local() {
        thread_local message_formats formats;
        return formats;
    }

    /**
     * @brief Append @p entry's message, formatted from @p fmt, to @p out
     * @throws std::format_error where std::format would; @p out may then hold
     *         part of the message, which the caller discards
     */
    void append(std::string& out, std::string_view fmt, const LogEntry& entry) {
        if ((entry.flags & kEntryStaticFormat) && fmt.data()) {
            render(out, fmt, entry, find(fmt, entry.arg_count));
            return;
        }
        const mark scratch = mark_now();
        try {
            render(out, fmt, entry, parse(fmt, entry.arg_count));
        } catch (...) {
            rewind(scratch);
            throw;
        }
        rewind(scratch);
    }

private:
    struct op_range {
        uint32_t begin;
        uint32_t end;
    };

    struct slot {
        const char* ptr = nullptr;  // null marks an empty slot
        uint32_t len = 0;
        uint8_t arg_count = 0;
        op_range ops{};
        size_t text = 0;            // offset of the text's copy in texts_
    };

    /// Sizes of the parse output, to roll a parse back to.
    struct mark {
        size_t ops;
        size_t pieces;
        size_t specs;
    };

    static constexpr size_t kInitialSlots = 256;  // power of two

    static size_t hash(const char* ptr) noexcept {
        // Fibonacci hashing: literals sit at small, aligned strides, which a
        // plain mask of the address would pile into a few slots.
        return static_cast<size_t>(
            (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(ptr)) * 0x9E3779B97F4A7C15ull) >> 32);
    }

    SLICK_LOGGER_FORCE_INLINE op_range find(std::string_view fmt, uint8_t arg_count) {
        if (!slots_.empty()) {
            const size_t mask = slots_.size() - 1;
            for (size_t i = hash(fmt.data()) & mask;; i = (i + 1) & mask) {
                slot& s = slots_[i];
                if (s.ptr == fmt.data() && s.len == fmt.size() && s.arg_count == arg_count) {
                    if (std::memcmp(texts_.data() + s.text, fmt.data(), fmt.size()) == 0) [[likely]] {
                        return s.ops;
                    }
                    return reparse(s, fmt);
                }
                if (!s.ptr) {
                    break;
                }
            }
        }
        return insert(fmt, arg_count);
    }

    op_range insert(std::string_view fmt, uint8_t arg_count) {
        const mark before = mark_now();
        const size_t text = texts_.size();
        try {
            const op_range ops = parse(fmt, arg_count);
            texts_.append(fmt);
            // Kept at most half full, so a probe stays short.
            if ((used_ + 1) * 2 > slots_.size()) {
                grow();
            }
            place(slot{fmt.data(), static_cast<uint32_t>(fmt.size()), arg_count, ops, text});
            ++used_;
            return ops;
        } catch (...) {
            rewind(before);
            texts_.resize(text);
            throw;
        }
    }

    /// New text at a cached address. The old parse is left where it is, unused:
    /// this only happens when a module is swapped, so there is little to reclaim.
    op_range reparse(slot& s, std::string_view fmt) {
        const mark before = mark_now();
        try {
            s.ops = parse(fmt, s.arg_count);
        } catch (...) {
            rewind(before);
            throw;
        }
        std::memcpy(texts_.data() + s.text, fmt.data(), fmt.size());
        return s.ops;
    }

    void grow() {
        std::vector<slot> old(slots_.empty() ? kInitialSlots : slots_.size() * 2);
        old.swap(slots_);
        for (const slot& s : old) {
            if (s.ptr) {
                place(s);
            }
        }
    }

    void place(const slot& s) noexcept {
        const size_t mask = slots_.size() - 1;
        size_t i = hash(s.ptr) & mask;
        while (slots_[i].ptr) {
            i = (i + 1) & mask;
        }
        slots_[i] = s;
    }

    mark mark_now() const noexcept { return {ops_.size(), pieces_.size(), specs_.size()}; }

    void rewind(const mark& m) noexcept {
        ops_.resize(m.ops);
        pieces_.resize(m.pieces);
        specs_.resize(m.specs);
    }

    void emit(format_op::kind type, size_t index, size_t off, size_t len) {
        ops_.push_back(format_op{type, static_cast<uint8_t>(index),
                                 static_cast<uint32_t>(off), static_cast<uint32_t>(len)});
    }

    /**
     * @brief Parse @p fmt into ops appended to ops_, as fields over @p arg_count arguments
     *
     * Resolves everything the text and the argument count settle, which is all
     * of it but the values of nested width/precision fields. Never throws a
     * format error itself: a lone '}' becomes an op that throws when replayed,
     * so a line fails the same way, and at the same point, whether its format
     * was cached or not.
     */
    op_range parse(std::string_view fmt, uint8_t arg_count) {
        const size_t begin = ops_.size();

        // Text runs that turn out adjacent ("a{{b" is "a{" then "b") become one
        // op, so an escaped brace costs no extra append.
        auto literal = [&](size_t off, size_t len) {
            if (len == 0) {
                return;
            }
            if (ops_.size() > begin) {
                format_op& last = ops_.back();
                if (last.type == format_op::kind::literal && last.off + last.len == off) {
                    last.len += static_cast<uint32_t>(len);
                    return;
                }
            }
            emit(format_op::kind::literal, 0, off, len);
        };

        size_t pos = 0;
        uint8_t arg_index = 0;

        while (pos < fmt.length()) {
            const size_t brace_start = fmt.find_first_of("{}", pos);
            if (brace_start == std::string_view::npos) {
                literal(pos, fmt.length() - pos);
                break;
            }

            if (fmt[brace_start] == '{' &&
                brace_start + 1 < fmt.length() &&
                fmt[brace_start + 1] == '{') {
                literal(pos, brace_start + 1 - pos);  // keeps one of the two
                pos = brace_start + 2;
                continue;
            }

            if (fmt[brace_start] == '}') {
                if (brace_start + 1 < fmt.length() &&
                    fmt[brace_start + 1] == '}') {
                    literal(pos, brace_start + 1 - pos);
                    pos = brace_start + 2;
                    continue;
                }
                // Nothing past this point can reach the output.
                literal(pos, brace_start - pos);
                emit(format_op::kind::unmatched, 0, 0, 0);
                break;
            }

            literal(pos, brace_start - pos);

            // Find this field's closing brace. The spec may itself contain
            // replacement fields, for a dynamic width or precision
            // ("{:{}.{}f}"), so the first '}' is not necessarily the one that
            // ends the field; step over a nested field rather than stopping
            // inside it. A nested field cannot nest any further, so one level
            // is all the grammar allows for.
            //
            // Only a '{' inside the format spec starts one: everything before
            // the ':' is the argument index, which is digits alone. Reading a
            // '{' there as nested would change what a malformed string like
            // "{unclosed and {}" means, and it is not a nested field anyway.
            size_t brace_end = brace_start + 1;
            bool in_spec = false;
            while (brace_end < fmt.length() && fmt[brace_end] != '}') {
                if (fmt[brace_end] == ':') {
                    in_spec = true;
                } else if (in_spec && fmt[brace_end] == '{') {
                    const size_t nested_end = fmt.find('}', brace_end + 1);
                    if (nested_end == std::string_view::npos) {
                        break;
                    }
                    brace_end = nested_end + 1;
                    continue;
                }
                ++brace_end;
            }
            if (brace_end >= fmt.length() || fmt[brace_end] != '}') {
                // Malformed format string: the rest goes out as it is.
                literal(brace_start, fmt.length() - brace_start);
                break;
            }
            pos = brace_end + 1;

            // A placeholder may carry an explicit argument index ({0}, {1}, ...)
            // in front of the optional ':' format spec, so the parser has to
            // resolve the index itself: each argument is formatted against its
            // own single-argument spec.
            //
            // std::format rejects a format string that mixes explicit indices
            // with bare {} automatic placeholders. This parser tolerates the
            // mix (the two counters are independent) rather than losing the
            // whole log line to a format error.
            uint8_t resolved_index = 0;
            size_t spec_prefix_len = 0; // leading digits consumed from the placeholder
            if (brace_start + 1 < brace_end &&
                fmt[brace_start + 1] >= '0' && fmt[brace_start + 1] <= '9') {
                uint32_t id = 0;
                while (brace_start + 1 + spec_prefix_len < brace_end &&
                       fmt[brace_start + 1 + spec_prefix_len] >= '0' &&
                       fmt[brace_start + 1 + spec_prefix_len] <= '9') {
                    if (id < arg_count) {
                        // Once id reaches arg_count it is already out of range,
                        // and further digits can only push it further out, so
                        // stop accumulating there. Multiplying through a long
                        // digit run would overflow uint32_t and could wrap a
                        // huge index back onto a valid argument: "{4294967296}"
                        // would otherwise select argument 0.
                        id = id * 10 + static_cast<uint32_t>(fmt[brace_start + 1 + spec_prefix_len] - '0');
                    }
                    ++spec_prefix_len;
                }
                if (id >= arg_count) {
                    // Not enough arguments. A manual index: the automatic
                    // counter stays untouched.
                    emit(format_op::kind::missing, 0, 0, 0);
                    continue;
                }
                resolved_index = static_cast<uint8_t>(id);
            } else {
                if (arg_index >= arg_count) {
                    // Not enough arguments
                    emit(format_op::kind::missing, 0, 0, 0);
                    continue;
                }
                // Claimed here rather than at the end of the iteration: a nested
                // width or precision field takes the *next* automatic argument,
                // so this field's own has to be spoken for before the spec below
                // is walked.
                resolved_index = arg_index++;
            }

            // Rebuild the spec as a single-argument one. The explicit index is
            // dropped ({1:>8} -> {:>8}, {1} -> {}), and a nested width or
            // precision field is cut out, to be replaced on each line by the
            // decimal value of the argument it names ({0:{1}} over (x, 8) ->
            // {:8}). Substituting the value rather than forwarding the nested
            // field is what keeps every argument formatting against a
            // one-argument spec, which is what lets each ArgType hand
            // std::format its own union member.
            const size_t spec_off = specs_.size();
            const size_t pieces_begin = pieces_.size();
            size_t piece_off = spec_off;
            specs_ += '{';
            bool nested_arg_missing = false;
            bool spec_started = false; // same rule the scan above applied
            for (size_t i = brace_start + 1 + spec_prefix_len; i < brace_end; ) {
                const char ch = fmt[i];
                if (ch != '{' || !spec_started) {
                    spec_started = spec_started || ch == ':';
                    specs_ += ch;
                    ++i;
                    continue;
                }

                ++i; // step past the nested field's '{'
                uint32_t nested_id = 0;
                bool nested_explicit = false;
                while (i < brace_end && fmt[i] >= '0' && fmt[i] <= '9') {
                    if (nested_id < arg_count) {
                        nested_id = nested_id * 10 + static_cast<uint32_t>(fmt[i] - '0');
                    }
                    nested_explicit = true;
                    ++i;
                }
                if (i < brace_end && fmt[i] == '}') {
                    ++i; // step past the nested field's '}'
                }

                if (!nested_explicit) {
                    nested_id = arg_index;
                    if (arg_index < arg_count) {
                        ++arg_index; // as above, never past the end
                    }
                }
                if (nested_id >= arg_count) {
                    nested_arg_missing = true;
                    break;
                }
                pieces_.push_back(spec_piece{static_cast<uint32_t>(piece_off),
                                             static_cast<uint32_t>(specs_.size() - piece_off),
                                             static_cast<uint8_t>(nested_id)});
                piece_off = specs_.size();
            }

            const size_t piece_count = pieces_.size() - pieces_begin;
            if (nested_arg_missing) {
                // The width or precision names an argument that was never
                // passed, so there is no spec to format against. Reported as a
                // missing argument like any other, rather than as a format
                // error, which would cost the whole line. The fields before it
                // are still evaluated on each line, as they were read before
                // the missing one was found and may themselves be in error.
                if (piece_count == 0) {
                    specs_.resize(spec_off);
                    emit(format_op::kind::missing, 0, 0, 0);
                } else {
                    emit(format_op::kind::nested_missing, 0, pieces_begin, piece_count);
                }
                continue;
            }
            specs_ += '}';

            if (piece_count == 0 && specs_.size() - spec_off == 2) {
                // "{}", or "{1}" once its index is dropped: no spec to hand on.
                specs_.resize(spec_off);
                emit(format_op::kind::plain, resolved_index, 0, 0);
            } else if (piece_count == 0) {
                emit(format_op::kind::arg, resolved_index, spec_off, specs_.size() - spec_off);
            } else {
                pieces_.push_back(spec_piece{static_cast<uint32_t>(piece_off),
                                             static_cast<uint32_t>(specs_.size() - piece_off),
                                             spec_piece::kNoNested});
                emit(format_op::kind::nested, resolved_index, pieces_begin, piece_count + 1);
            }
        }

        return {static_cast<uint32_t>(begin), static_cast<uint32_t>(ops_.size())};
    }

    /// Build a nested op's spec into nested_spec_, substituting each nested
    /// field's argument value.
    void build_nested_spec(const LogEntry& entry, const format_op& op) {
        nested_spec_.clear();
        for (uint32_t p = op.off; p < op.off + op.len; ++p) {
            const spec_piece& piece = pieces_[p];
            nested_spec_.append(specs_.data() + piece.off, piece.len);
            if (piece.nested == spec_piece::kNoNested) {
                continue;
            }
            // A zero width is dropped rather than written out. A literal 0
            // in the width position is the zero-padding flag and not a
            // width at all ("{:0}" pads a number, and is rejected outright
            // for a text argument), whereas a width of zero just means no
            // minimum width, which is what leaving it out says.
            // Zero is a meaningful precision ("{:.0f}"), so only the width
            // case is dropped; the '.' that introduces a precision is
            // already in the spec by the time we get here.
            const uint64_t value = dynamic_spec_value(entry.args[piece.nested]);
            if (value != 0 || nested_spec_.back() == '.') {
                append_uint(nested_spec_, value);
            }
        }
    }

    void render(std::string& out, std::string_view fmt, const LogEntry& entry, op_range ops) {
        for (uint32_t i = ops.begin; i < ops.end; ++i) {
            const format_op& op = ops_[i];
            switch (op.type) {
                case format_op::kind::literal:
                    out.append(fmt.data() + op.off, op.len);
                    break;
                case format_op::kind::missing:
                    out += "<MISSING_ARG>";
                    break;
                case format_op::kind::plain:
                    append_plain_argument(out, entry.args[op.index]);
                    break;
                case format_op::kind::arg:
                    append_log_argument(out, std::string_view{specs_.data() + op.off, op.len},
                                        entry.args[op.index]);
                    break;
                case format_op::kind::nested:
                    build_nested_spec(entry, op);
                    append_log_argument(out, nested_spec_, entry.args[op.index]);
                    break;
                case format_op::kind::nested_missing:
                    build_nested_spec(entry, op);
                    out += "<MISSING_ARG>";
                    break;
                case format_op::kind::unmatched:
                    throw std::format_error("unmatched '}' in format string");
            }
        }
    }

    std::vector<slot> slots_;          // open addressing, power-of-two sized
    size_t used_ = 0;
    std::vector<format_op> ops_;       // every cached format's ops, back to back
    std::vector<spec_piece> pieces_;   // nested specs' pieces
    std::string specs_;                // spec text the ops and pieces point into
    std::string texts_;                // a copy of each cached format's text
    std::string nested_spec_;          // a nested spec, rebuilt per field
};

} // namespace detail

/**
 * @brief Append @p entry's formatted message to @p out
 * @return false if the message could not be formatted. What was appended is then
 *         the "[FORMAT_ERROR: ...]" text, never a partial message.
 *
 * The format string is only ever viewed, never copied, and every argument is
 * formatted straight into @p out, so a caller that reuses @p out formats a line
 * without allocating once the buffer has grown to fit. A literal format is
 * parsed only the first time it is seen; see detail::message_formats.
 */
inline bool append_formatted_message(std::string& out, const LogEntry& entry) {
    const std::string_view fmt = view_string_ref(entry.format);
    if (entry.arg_count == 0) {
        out += fmt;
        return true;
    }

    // Everything appended past here is rolled back if formatting fails, so the
    // error text replaces the partial message instead of trailing it.
    const size_t base = out.size();

    // std::make_format_args doesn't work with custom types on MSVC, so the format
    // specifiers are parsed by hand and applied to each argument, which keeps
    // std::format's behavior.
    try {
        out.reserve(base + fmt.size() + 256); // Reserve some space for formatting
        detail::message_formats::local().append(out, fmt, entry);
        return true;
    } catch (const std::format_error& e) {
        out.resize(base);
        out += "[FORMAT_ERROR: ";
        out += e.what();
        out += ']';
        return false;
    } catch (...) {
        out.resize(base);
        out += "[FORMAT_ERROR: Unknown format error]";
        return false;
    }
}

inline std::pair<std::string_view, bool> ISink::formatted_message(const LogEntry& entry) {
    detail::dispatch_message* const current = detail::current_dispatch();
    if (current && current->entry == &entry) {
        if (!current->formatted) {
            current->text.clear();
            current->good = append_formatted_message(current->text, entry);
            current->formatted = true;
        }
        return {current->text, current->good};
    }
    message_buffer_.clear();
    const bool good = append_formatted_message(message_buffer_, entry);
    return {message_buffer_, good};
}

inline std::pair<std::string, bool> ISink::format_log_message(const LogEntry& entry) {
    const auto [message, good] = formatted_message(entry);
    return {std::string(message), good};
}

inline void write_source_location(detail::line_writer& out, const LogEntry& entry) noexcept {
    if (!has_source_location(entry)) {
        return;
    }
    out.put(" [", 2);
    out.put(view_string_ref(entry.file));
    out.put(':');
    out.put_uint(entry.line);
    out.put(']');
}

/// Most write_source_location() writes, given the length of the file name.
inline constexpr size_t source_location_bound(size_t file_length) noexcept {
    return file_length + detail::kMaxUint32Digits + 4;  // " [", ':', ']'
}

/**
 * @brief Write the producing process id (and tag, when set) into a formatted line
 *
 * Only multi-process entries carry a pid, so single-process output is unaffected.
 */
inline void write_process_id(detail::line_writer& out, const LogEntry& entry) noexcept {
    if (entry.pid == 0) {
        return;
    }
    out.put(" [", 2);
    out.put_uint(entry.pid);
    if (entry.tag[0] != '\0') {
        out.put(':');
        out.put(entry.tag, detail::tag_length(entry.tag));
    }
    out.put(']');
}

/// Most write_process_id() writes. A bound rather than an exact size, so sizing
/// a line costs neither a digit count nor a scan of the tag.
inline constexpr size_t kProcessIdBound = detail::kMaxUint32Digits + SLICK_LOGGER_TAG_SIZE + 4;

/**
 * @brief Most write_default_layout() takes out of a line_writer's budget
 * @param file_length Length of the entry's source file name, 0 if it has none
 */
inline size_t default_layout_bound(const LogEntry& entry, const TimestampFormatter& timestamp_formatter,
                                   std::string_view level_name, std::string_view message,
                                   size_t file_length) noexcept {
    return timestamp_formatter.write_bound() + level_name.size() + message.size() + 4  // " [", "] "
           + (entry.pid ? kProcessIdBound : 0)
           + (has_source_location(entry) ? source_location_bound(file_length) : 0);
}

/// Length of the entry's source file name, or 0 when it carries no location.
inline size_t source_file_length(const LogEntry& entry) noexcept {
    return has_source_location(entry) ? view_string_ref(entry.file).size() : 0;
}

/**
 * @brief Write the built-in log line: "<time> [LEVEL][ [pid[:tag]]][ [file:line]] <message>"
 *
 * The one definition of the default layout. The no-pattern path and the %+ flag
 * both come here, so the two cannot drift apart. The timestamp is whatever the
 * sink is configured for, microseconds unless the caller changed it. The writer
 * must have default_layout_bound() left in its budget.
 */
inline void write_default_layout(detail::line_writer& out, const LogEntry& entry,
                                 const TimestampFormatter& timestamp_formatter,
                                 std::string_view level_name, std::string_view message) {
    timestamp_formatter.write(out, entry.timestamp);
    out.put(" [", 2);
    out.put(level_name);
    out.put(']');
    write_process_id(out, entry);
    write_source_location(out, entry);
    out.put(' ');
    out.put(message);
}

/// write_default_layout() for a caller holding a string rather than a writer.
inline void append_default_layout(std::string& out, const LogEntry& entry,
                                  const TimestampFormatter& timestamp_formatter,
                                  std::string_view level_name, std::string_view message) {
    detail::line_writer writer(out, default_layout_bound(entry, timestamp_formatter, level_name,
                                                         message, source_file_length(entry)));
    write_default_layout(writer, entry, timestamp_formatter, level_name, message);
    writer.finish();
}

inline PatternFormatter::Flag PatternFormatter::flag_for(char c, std::string_view pattern) {
    switch (c) {
        case 'v': return Flag::kMessage;
        case 'l': return Flag::kLevel;
        case 'L': return Flag::kLevelShort;
        case 'P': return Flag::kProcessId;
        case 'k': return Flag::kTag;
        case 'n': return Flag::kSinkName;
        case 's': return Flag::kSourceFile;
        case '#': return Flag::kSourceLine;
        case '@': return Flag::kSourceLoc;
        case 'Y': return Flag::kYear4;
        case 'y': return Flag::kYear2;
        case 'm': return Flag::kMonth;
        case 'd': return Flag::kDay;
        case 'H': return Flag::kHour24;
        case 'I': return Flag::kHour12;
        case 'p': return Flag::kAmPm;
        case 'M': return Flag::kMinute;
        case 'S': return Flag::kSecond;
        case 'e': return Flag::kMillis;
        case 'f': return Flag::kMicros;
        case 'F': return Flag::kNanos;
        case 'T': return Flag::kTimeHMS;
        case 'D': return Flag::kDateMDY;
        case 'c': return Flag::kDateTimeFull;
        case 'E': return Flag::kEpochSeconds;
        case 'a': return Flag::kWeekdayShort;
        case 'A': return Flag::kWeekdayLong;
        case 'b': return Flag::kMonthShort;
        case 'B': return Flag::kMonthLong;
        case '^': return Flag::kColorBegin;
        case '$': return Flag::kColorEnd;
        case '+': return Flag::kDefaultHeader;
        case 'q': return Flag::kConfiguredTimestamp;
        case 't':
        #if SLICK_LOGGER_ENABLE_THREAD_ID
            return Flag::kThreadId;
        #else
            throw std::invalid_argument(
                "slick-logger: pattern flag '%t' needs SLICK_LOGGER_ENABLE_THREAD_ID, which "
                "this build switched off, so every entry would render a thread id of 0. "
                "Pattern: " + std::string(pattern));
        #endif

        // spdlog flags this logger has no data for. Named apart from the unknown
        // case so the message can say why rather than just "unrecognized".
        case '!': case 'g': case 'o': case 'i': case 'u': case 'O': case 'z':
            throw std::invalid_argument(
                std::string("slick-logger: pattern flag '%") + c + "' is not supported. See "
                "PatternFormatter for the flags that are. Pattern: " + std::string(pattern));

        default:
            throw std::invalid_argument(
                std::string("slick-logger: unknown pattern flag '%") + c + "' in pattern: "
                + std::string(pattern));
    }
}

inline void PatternFormatter::compile(std::string_view pattern) {
    ops_.clear();
    literals_.clear();
    pattern_.assign(pattern);
    has_color_range_ = false;
    needs_cache_ = false;
    needs_subsecond_ = false;

    // Literal runs are accumulated and flushed as one op each, so "a%lb%vc" costs
    // three literal ops rather than one per character.
    std::string literal;
    auto flush_literal = [&]() {
        if (literal.empty()) {
            return;
        }
        Op op;
        op.flag = Flag::kLiteral;
        op.literal_off = static_cast<uint32_t>(literals_.size());
        op.literal_len = static_cast<uint32_t>(literal.size());
        literals_ += literal;
        literal.clear();
        ops_.push_back(op);
    };

    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] != '%') {
            literal += pattern[i];
            continue;
        }

        // "%[-][width]<flag>"
        size_t j = i + 1;
        bool left_align = false;
        uint32_t width = 0;
        if (j < pattern.size() && pattern[j] == '-') {
            left_align = true;
            ++j;
        }
        while (j < pattern.size() && pattern[j] >= '0' && pattern[j] <= '9') {
            width = std::min(width * 10 + static_cast<uint32_t>(pattern[j] - '0'), kMaxFieldWidth);
            ++j;
        }
        if (j >= pattern.size()) {
            throw std::invalid_argument(
                "slick-logger: pattern ends with a dangling '%': " + std::string(pattern));
        }
        if (pattern[j] == '%') {
            // "%-5%" would silently drop the -5. A width on an escaped percent is
            // meaningless, so it is far more likely a mistyped flag than intent.
            if (left_align || width != 0) {
                throw std::invalid_argument(
                    "slick-logger: '%%' takes no width or alignment; did you mean a flag "
                    "letter? Pattern: " + std::string(pattern));
            }
            literal += '%';
            i = j;
            continue;
        }

        // Resolved before the literal is flushed so an invalid flag throws with
        // the formatter still untouched.
        const Flag flag = flag_for(pattern[j], pattern);
        flush_literal();

        Op op;
        op.flag = flag;
        op.left_align = left_align;
        op.width = static_cast<uint8_t>(width);
        ops_.push_back(op);

        if (flag == Flag::kColorBegin) {
            has_color_range_ = true;
        }
        if (flag_needs_cache(flag)) {
            needs_cache_ = true;
        } else if (flag == Flag::kMillis || flag == Flag::kMicros || flag == Flag::kNanos) {
            needs_subsecond_ = true;
        }
        // %+ renders the message itself, and the level flags need to know whether
        // formatting the message failed, so all four force the format pass.
        if (flag == Flag::kMessage || flag == Flag::kDefaultHeader ||
            flag == Flag::kLevel || flag == Flag::kLevelShort) {
            needs_message_ = true;
        }
        i = j;
    }
    flush_literal();

    // Whether the last %^ was ever closed. Fixed by the op list, so it is settled
    // here rather than tracked per line.
    color_left_open_ = false;
    for (const Op& op : ops_) {
        if (op.flag == Flag::kColorBegin) {
            color_left_open_ = true;
        } else if (op.flag == Flag::kColorEnd) {
            color_left_open_ = false;
        }
    }

    fuse_cached_slices();
    fuse_literal_prefixes();

    // Tallied from the fused ops, whose slices are what actually gets written.
    fixed_bound_ = 0;
    message_count_ = level_name_count_ = sink_name_count_ = source_file_count_ = 0;
    color_begin_count_ = color_end_count_ = timestamp_count_ = default_layout_count_ = 0;
    for (const Op& op : ops_) {
        fixed_bound_ += op.prefix_len + fixed_length(op) + op.width;
        switch (op.flag) {
            case Flag::kMessage:             ++message_count_; break;
            case Flag::kLevel:               ++level_name_count_; break;
            case Flag::kSinkName:            ++sink_name_count_; break;
            case Flag::kSourceFile:
            case Flag::kSourceLoc:           ++source_file_count_; break;
            case Flag::kColorBegin:          ++color_begin_count_; break;
            case Flag::kColorEnd:            ++color_end_count_; break;
            case Flag::kConfiguredTimestamp: ++timestamp_count_; break;
            case Flag::kDefaultHeader:       ++default_layout_count_; break;
            default: break;
        }
    }
}

inline size_t PatternFormatter::fixed_length(const Op& op) noexcept {
    using namespace detail;
    switch (op.flag) {
        case Flag::kCachedSlice:    return op.literal_len + (op.frac_digits ? 1 + op.frac_digits : 0);
        case Flag::kLiteral:        return op.literal_len;
        case Flag::kLevelShort:     return 1;
        case Flag::kThreadId:
        case Flag::kProcessId:
        case Flag::kSourceLine:     return kMaxUint32Digits;
        case Flag::kSourceLoc:      return kMaxUint32Digits + 1;  // the file is counted per line
        case Flag::kTag:            return SLICK_LOGGER_TAG_SIZE;
        case Flag::kYear4:          return 4;
        case Flag::kYear2: case Flag::kMonth: case Flag::kDay:
        case Flag::kHour24: case Flag::kHour12: case Flag::kAmPm:
        case Flag::kMinute: case Flag::kSecond: return 2;
        case Flag::kMillis:
        case Flag::kMicros:
        case Flag::kNanos:          return subsecond_digits(op.flag);
        case Flag::kTimeHMS:        return kTimeLen;
        case Flag::kDateMDY:        return 8;
        case Flag::kDateTimeFull:   return 24;
        case Flag::kEpochSeconds:   return kMaxUint64Digits;
        case Flag::kWeekdayShort:
        case Flag::kMonthShort:     return 3;
        case Flag::kWeekdayLong:
        case Flag::kMonthLong:      return kMaxDayOrMonthName;
        // Supplied by the line; see line_bound().
        case Flag::kMessage: case Flag::kLevel: case Flag::kSinkName: case Flag::kSourceFile:
        case Flag::kColorBegin: case Flag::kColorEnd:
        case Flag::kDefaultHeader: case Flag::kConfiguredTimestamp:
            return 0;
    }
    return 0;
}

SLICK_LOGGER_FORCE_INLINE size_t PatternFormatter::line_bound(const LogEntry& entry,
                                                              const Context& ctx) const noexcept {
    size_t bound = fixed_bound_ + message_count_ * ctx.message.size()
                   + level_name_count_ * ctx.level_name.size()
                   + sink_name_count_ * ctx.sink_name.size()
                   // One more of each for the escapes format() wraps a line in
                   // itself, or closes a range left open with.
                   + (color_begin_count_ + 1) * ctx.color_start.size()
                   + (color_end_count_ + 1) * ctx.color_end.size();
    const size_t file_length =
        (source_file_count_ || default_layout_count_) ? source_file_length(entry) : 0;
    bound += source_file_count_ * file_length;
    if (ctx.timestamp) {
        bound += timestamp_count_ * ctx.timestamp->write_bound();
        if (default_layout_count_) {
            bound += default_layout_count_ * default_layout_bound(entry, *ctx.timestamp,
                                                                  ctx.level_name, ctx.message,
                                                                  file_length);
        }
    }
    return bound;
}

inline bool PatternFormatter::flag_needs_cache(Flag flag) noexcept {
    switch (flag) {
        // A fused run is only ever built out of the calendar flags below, so it
        // belongs here with them.
        case Flag::kCachedSlice:
        case Flag::kYear4: case Flag::kYear2: case Flag::kMonth: case Flag::kDay:
        case Flag::kHour24: case Flag::kHour12: case Flag::kAmPm:
        case Flag::kMinute: case Flag::kSecond:
        case Flag::kTimeHMS: case Flag::kDateMDY: case Flag::kDateTimeFull:
        case Flag::kWeekdayShort: case Flag::kWeekdayLong:
        case Flag::kMonthShort: case Flag::kMonthLong:
            return true;
        // %+ and %q render a timestamp of their own through TimestampFormatter,
        // which keeps its own cache lookup, so they do not need one here either.
        default:
            return false;
    }
}

inline bool PatternFormatter::cached_slice_for(Flag flag, size_t& offset, size_t& length) noexcept {
    switch (flag) {
        case Flag::kYear4:   offset = 0;  length = 4; return true;
        case Flag::kYear2:   offset = 2;  length = 2; return true;
        case Flag::kMonth:   offset = 5;  length = 2; return true;
        case Flag::kDay:     offset = 8;  length = 2; return true;
        case Flag::kHour24:  offset = 11; length = 2; return true;
        case Flag::kMinute:  offset = 14; length = 2; return true;
        case Flag::kSecond:  offset = 17; length = 2; return true;
        case Flag::kTimeHMS: offset = detail::kTimeOffset; length = detail::kTimeLen; return true;
        default: return false;
    }
}

inline bool PatternFormatter::literal_matches_cached(std::string_view literal,
                                                     size_t offset) noexcept {
    if (offset + literal.size() > detail::kDateTimeLen) {
        return false;
    }
    for (size_t i = 0; i < literal.size(); ++i) {
        // Only separators can match: a digit position varies per timestamp, so a
        // literal digit there would be a coincidence this must not act on.
        if (literal[i] != cached_separator_at(offset + i)) {
            return false;
        }
    }
    return true;
}

inline void PatternFormatter::fuse_cached_slices() {
    std::vector<Op> fused;
    fused.reserve(ops_.size());

    for (const Op& op : ops_) {
        size_t offset = 0;
        size_t length = 0;

        // "<slice>.%f": the separator is the literal just fused past the slice.
        // Checked before anything else touches fused.back(), which is that literal.
        const uint32_t frac_digits = subsecond_digits(op.flag);
        if (frac_digits && op.width == 0 && fused.size() >= 2 &&
            fused.back().flag == Flag::kLiteral && fused.back().literal_len == 1 &&
            fused[fused.size() - 2].flag == Flag::kCachedSlice &&
            fused[fused.size() - 2].frac_digits == 0) {
            const char separator = literals_[fused.back().literal_off];
            fused.pop_back();
            fused.back().frac_sep = separator;
            fused.back().frac_digits = static_cast<uint8_t>(frac_digits);
            continue;
        }

        // A padded field has to stay its own op: the padding is measured against
        // that field alone, not against whatever it would be fused with. Nor can
        // a slice grow once it has a fraction, which it writes last.
        if (op.width == 0 && !fused.empty() && fused.back().flag == Flag::kCachedSlice &&
            fused.back().frac_digits == 0) {
            Op& run = fused.back();
            const size_t run_end = run.literal_off + run.literal_len;

            if (cached_slice_for(op.flag, offset, length) && offset == run_end) {
                run.literal_len += static_cast<uint32_t>(length);
                continue;
            }
            if (op.flag == Flag::kLiteral &&
                literal_matches_cached(std::string_view{literals_}.substr(op.literal_off, op.literal_len),
                                       run_end)) {
                run.literal_len += op.literal_len;
                continue;
            }
        }

        if (op.width == 0 && cached_slice_for(op.flag, offset, length)) {
            Op slice;
            slice.flag = Flag::kCachedSlice;
            slice.literal_off = static_cast<uint32_t>(offset);
            slice.literal_len = static_cast<uint32_t>(length);
            fused.push_back(slice);
            continue;
        }

        fused.push_back(op);
    }

    ops_ = std::move(fused);
}

inline void PatternFormatter::fuse_literal_prefixes() {
    std::vector<Op> fused;
    fused.reserve(ops_.size());

    for (size_t i = 0; i < ops_.size(); ++i) {
        const Op& op = ops_[i];
        if (op.flag == Flag::kLiteral && i + 1 < ops_.size() && ops_[i + 1].flag != Flag::kLiteral) {
            Op next = ops_[++i];
            next.prefix_off = op.literal_off;
            next.prefix_len = op.literal_len;
            fused.push_back(next);
            continue;
        }
        fused.push_back(op);
    }

    ops_ = std::move(fused);
}

// Forced inline: this is the body of format()'s loop, and a call per op cost
// more than most ops' own work.
SLICK_LOGGER_FORCE_INLINE void PatternFormatter::write_op(detail::line_writer& out, const Op& op,
                                                          const LogEntry& entry, const Context& ctx,
                                                          const detail::second_cache* cache,
                                                          uint32_t subsecond_ns) const {
    using namespace detail;

    // Every date and time flag slices the "YYYY-MM-DD HH:MM:SS" text that
    // cached_second() renders once per whole second, so none of them convert a
    // time_t or touch the locale. The caller supplies a cache for exactly the
    // flags that read one, the epoch placeholder standing in when localtime
    // fails, so a flag missing from flag_needs_cache() is a bug in that list
    // rather than a null this should quietly render around.
    assert(!flag_needs_cache(op.flag) || cache != nullptr);

    switch (op.flag) {
        case Flag::kCachedSlice:
            out.put(cache->date_time + op.literal_off, op.literal_len);
            if (op.frac_digits) {
                out.put(op.frac_sep);
                write_subsecond(out.cursor(), subsecond_ns, op.frac_digits);
                out.advance(op.frac_digits);
            }
            break;
        case Flag::kLiteral:
            out.put(literals_.data() + op.literal_off, op.literal_len);
            break;
        case Flag::kMessage:
            out.put(ctx.message);
            break;
        case Flag::kLevel:
            out.put(ctx.level_name);
            break;
        case Flag::kLevelShort:
            out.put(to_short_string(ctx.level)[0]);
            break;
        case Flag::kThreadId:
            out.put_uint(entry.thread_id);
            break;
        case Flag::kProcessId:
            // A Local-mode entry carries no pid, but it was produced right here,
            // so print this process rather than a bare zero.
            out.put_uint(entry.pid ? entry.pid : current_process_id());
            break;
        case Flag::kTag:
            out.put(entry.tag, detail::tag_length(entry.tag));
            break;
        case Flag::kSinkName:
            out.put(ctx.sink_name);
            break;
        case Flag::kSourceFile:
            if (has_source_location(entry)) {
                out.put(view_string_ref(entry.file));
            }
            break;
        case Flag::kSourceLine:
            if (has_source_location(entry)) {
                out.put_uint(entry.line);
            }
            break;
        case Flag::kSourceLoc:
            if (has_source_location(entry)) {
                out.put(view_string_ref(entry.file));
                out.put(':');
                out.put_uint(entry.line);
            }
            break;
        case Flag::kYear4:   out.put(cache->date_time, 4); break;
        case Flag::kYear2:   out.put(cache->date_time + 2, 2); break;
        case Flag::kMonth:   out.put(cache->date_time + 5, 2); break;
        case Flag::kDay:     out.put(cache->date_time + 8, 2); break;
        case Flag::kHour24:  out.put(cache->date_time + 11, 2); break;
        case Flag::kMinute:  out.put(cache->date_time + 14, 2); break;
        case Flag::kSecond:  out.put(cache->date_time + 17, 2); break;
        case Flag::kTimeHMS: out.put(cache->date_time + kTimeOffset, kTimeLen); break;
        case Flag::kHour12: {
            int hour = cache->tm.tm_hour % 12;
            if (hour == 0) {
                hour = 12;
            }
            write_2_digits(out.cursor(), static_cast<uint32_t>(hour));
            out.advance(2);
            break;
        }
        case Flag::kAmPm:
            out.put((cache->tm.tm_hour < 12) ? "AM" : "PM", 2);
            break;
        // Fixed-width digits are rendered in place: the writer's budget already
        // holds fixed_length() for them.
        case Flag::kMillis:
        case Flag::kMicros:
        case Flag::kNanos: {
            const uint32_t digits = subsecond_digits(op.flag);
            write_subsecond(out.cursor(), subsecond_ns, digits);
            out.advance(digits);
            break;
        }
        case Flag::kDateMDY: {
            char* p = out.cursor();
            std::memcpy(p, cache->date_time + 5, 2);      // MM
            p[2] = '/';
            std::memcpy(p + 3, cache->date_time + 8, 2);  // DD
            p[5] = '/';
            std::memcpy(p + 6, cache->date_time + 2, 2);  // YY
            out.advance(8);
            break;
        }
        case Flag::kDateTimeFull:
            // "Www Mmm DD HH:MM:SS YYYY", the shape std::asctime produces.
            out.put(weekday_short(cache->tm.tm_wday));
            out.put(' ');
            out.put(month_short(cache->tm.tm_mon));
            out.put(' ');
            out.put(cache->date_time + 8, 2);
            out.put(' ');
            out.put(cache->date_time + kTimeOffset, kTimeLen);
            out.put(' ');
            out.put(cache->date_time, 4);
            break;
        case Flag::kEpochSeconds:
            out.put_uint(entry.timestamp / 1000000000ULL);
            break;
        case Flag::kWeekdayShort: out.put(weekday_short(cache->tm.tm_wday)); break;
        case Flag::kWeekdayLong:  out.put(weekday_long(cache->tm.tm_wday)); break;
        case Flag::kMonthShort:   out.put(month_short(cache->tm.tm_mon)); break;
        case Flag::kMonthLong:    out.put(month_long(cache->tm.tm_mon)); break;
        case Flag::kColorBegin:   out.put(ctx.color_start); break;
        case Flag::kColorEnd:     out.put(ctx.color_end); break;
        case Flag::kDefaultHeader:
            if (ctx.timestamp) {
                write_default_layout(out, entry, *ctx.timestamp, ctx.level_name, ctx.message);
            }
            break;
        case Flag::kConfiguredTimestamp:
            if (ctx.timestamp) {
                ctx.timestamp->write(out, entry.timestamp);
            }
            break;
    }
}

inline void PatternFormatter::format(std::string& out, const LogEntry& entry,
                                     const Context& ctx) const {
    // Null exactly when the pattern renders no calendar field, which is the only
    // case in which nothing reads it: every op that does is a flag_needs_cache()
    // flag, and those are what set needs_cache_. When one is present the pointer
    // is never null: a localtime failure renders the same 1970 placeholder the
    // built-in layout uses, which keeps every date op free of a null check.
    const detail::second_cache* cache = nullptr;
    if (needs_cache_) {
        cache = detail::cached_second(static_cast<int64_t>(entry.timestamp / 1000000000ULL));
        if (!cache) [[unlikely]] {
            cache = &detail::epoch_fallback_cache();
        }
    }
    uint32_t subsecond_ns = 0;
    if (needs_subsecond_) {
        subsecond_ns = static_cast<uint32_t>(entry.timestamp % 1000000000ULL);
    }

    // Sized once for the whole line, so no op below checks capacity or grows.
    detail::line_writer writer(out, line_bound(entry, ctx));

    // A pattern that does not mark its own range colors the whole line, which is
    // what the built-in layout does.
    const bool wrap_color = !ctx.color_start.empty() && !has_color_range_;
    if (wrap_color) {
        writer.put(ctx.color_start);
    }

    // write_op() is forced inline, so it appears here exactly once: a second
    // copy for padded fields would double the loop and crowd the inliner out of
    // everything the op bodies call.
    for (const Op& op : ops_) {
        // Most ops carry no prefix. One test skips copy_bytes()' whole size ladder.
        if (op.prefix_len != 0) {
            writer.put(literals_.data() + op.prefix_off, op.prefix_len);
        }
        const size_t start = writer.offset();
        write_op(writer, op, entry, ctx, cache, subsecond_ns);
        if (op.width != 0) {
            writer.pad_from(start, op.width, op.left_align);
        }
    }

    if (wrap_color) {
        writer.put(ctx.color_end);
    } else if (color_left_open_) {
        // "%^" with no "%$" means "color from here to the end of the line", not
        // "leave the terminal tinted for everything printed afterwards".
        writer.put(ctx.color_end);
    }
    writer.finish();
}

inline void ISink::publish_active_pattern() noexcept {
    active_pattern_.store(explicit_pattern_ ? explicit_pattern_ : inherited_pattern_,
                          std::memory_order_release);
}

inline void ISink::set_pattern(std::string_view pattern) {
    // Compiled before anything is assigned, so an invalid pattern throws with the
    // sink still on the layout it already had.
    explicit_pattern_ = owned_patterns_.get(pattern);
    publish_active_pattern();
}

inline void ISink::apply_default_pattern(std::shared_ptr<detail::pattern_store> store,
                                        const PatternFormatter* compiled) noexcept {
    // Recorded even while an explicit pattern wins, so that clearing the
    // explicit one later falls back to the default in force at that moment.
    inherited_store_ = std::move(store);
    inherited_pattern_ = compiled;
    publish_active_pattern();
}

inline std::string_view ISink::pattern() const noexcept {
    const PatternFormatter* active = active_pattern_.load(std::memory_order_acquire);
    return active ? std::string_view{active->pattern()} : std::string_view{};
}

inline void ISink::set_timestamp_format(TimestampFormatter::Format format) {
    timestamp_formatter_ = TimestampFormatter(format);
}

inline void ISink::set_timestamp_format(const std::string& custom_format) {
    timestamp_formatter_ = TimestampFormatter(custom_format);
}

inline std::string_view ISink::format_log_entry(const LogEntry& entry,
                                                ColorFn color_for,
                                                std::string_view color_end) {
    format_buffer_.clear();
    append_log_entry(format_buffer_, entry, color_for, color_end);
    return format_buffer_;
}

inline void ISink::append_log_entry(std::string& out, const LogEntry& entry,
                                    ColorFn color_for, std::string_view color_end) {
    const PatternFormatter* active = active_pattern_.load(std::memory_order_acquire);

    // The message comes first because a format error overrides the level that
    // gets printed, so neither the level nor its color can be resolved until the
    // message has been built. A pattern that renders neither skips the whole
    // std::format pass; needs_message() is what says so. When it is needed, the
    // logger formats it once per entry however many sinks render it.
    std::string_view message;
    bool good = true;
    if (!active || active->needs_message()) {
        std::tie(message, good) = formatted_message(entry);
    }
    // A message that could not be formatted is reported at ERROR whatever it was
    // logged at. Derived once here so every level-rendering flag, and the color,
    // agree on what the line says.
    const LogLevel level = good ? entry.level : LogLevel::L_ERROR;
    const std::string_view level_name = to_string(level);
    const std::string_view color_start = color_for ? color_for(level) : std::string_view{};

    if (active) {
        PatternFormatter::Context ctx;
        ctx.message = message;
        ctx.level = level;
        ctx.level_name = level_name;
        ctx.sink_name = name_;
        ctx.timestamp = &timestamp_formatter_;
        ctx.color_start = color_start;
        ctx.color_end = color_end;
        active->format(out, entry, ctx);
    } else {
        detail::line_writer writer(out,
                                   color_start.size() + color_end.size()
                                   + default_layout_bound(entry, timestamp_formatter_, level_name,
                                                          message, source_file_length(entry)));
        writer.put(color_start);
        write_default_layout(writer, entry, timestamp_formatter_, level_name, message);
        writer.put(color_end);
        writer.finish();
    }
}

inline ConsoleSink::ConsoleSink(bool use_colors, bool use_stderr_for_errors,
                                TimestampFormatter::Format timestamp_format, std::string&& name)
    : ISink(std::move(name)), use_colors_(use_colors), use_stderr_for_errors_(use_stderr_for_errors) {
    set_timestamp_format(timestamp_format);
}

inline ConsoleSink::ConsoleSink(const std::string& custom_timestamp_format, bool use_colors,
                                bool use_stderr_for_errors, std::string&& name)
    : ISink(std::move(name)), use_colors_(use_colors), use_stderr_for_errors_(use_stderr_for_errors) {
    set_timestamp_format(custom_timestamp_format);
}

inline void ConsoleSink::write(const LogEntry& entry) {
    // The color follows the level the line reports, not entry.level: an entry
    // whose message will not format prints as ERROR and must look like it.
    const std::string_view formatted = use_colors_
        ? format_log_entry(entry, &get_color_code, get_reset_code())
        : format_log_entry(entry);

    if (use_stderr_for_errors_ && (entry.level >= LogLevel::L_WARN)) {
        std::cerr << formatted << "\n";
    } else {
        std::cout << formatted << "\n";
    }
}

inline void ConsoleSink::flush() {
    std::cout.flush();
    std::cerr.flush();
}

inline std::string_view ConsoleSink::get_color_code(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::L_TRACE: return "\033[90m";   // Dark gray
        case LogLevel::L_DEBUG: return "\033[36m";   // Cyan
        case LogLevel::L_INFO: return "\033[32m";    // Green
        case LogLevel::L_WARN: return "\033[33m";    // Yellow
        case LogLevel::L_ERROR: return "\033[31m";     // Red
        case LogLevel::L_FATAL: return "\033[91m";   // Bright red
        default: return "";
    }
}

inline std::string_view ConsoleSink::get_reset_code() noexcept {
    return "\033[0m";
}

inline void FileSinkBase::open_stream(const std::filesystem::path& path, std::ios::openmode mode) {
    // The buffer must be installed while the stream is closed to take effect. Every
    // caller either opens for the first time or has just closed the previous file.
    detail::open_buffered_stream(file_stream_, stream_buffer_, path, mode, kStreamBufferSize);
}

inline FileSinkBase::FileSinkBase(const std::filesystem::path& file_path, std::ios::openmode mode,
                                  std::string&& name)
    : ISink(std::move(name)), file_path_(file_path) {
    open_stream(file_path_, mode);
    if (!file_stream_) {
        throw std::runtime_error("Failed to open log file: " + file_path_.string());
    }
}

inline FileSinkBase::~FileSinkBase() {
    write_cached();
}

inline void FileSinkBase::flush() {
    write_cached();
    if (file_stream_) {
        file_stream_.flush();
    }
}

inline void FileSinkBase::close_stream() {
    write_cached();
    file_stream_.close();
}

inline void FileSinkBase::write_cached() {
    if (!write_cache_.empty()) {
        // A failed stream drops the batch, as it would have dropped each line.
        file_stream_.write(write_cache_.data(), static_cast<std::streamsize>(write_cache_.size()));
        write_cache_.clear();
    }
}

inline size_t FileSinkBase::write_line(const LogEntry& entry) {
    if (write_cache_.capacity() < write_cache_size_) [[unlikely]] {
        // Once, with room for the line that crosses the threshold, so filling
        // the cache never reallocates it.
        write_cache_.reserve(write_cache_size_ + write_cache_size_ / 8 + 4096);
    }
    const size_t start = write_cache_.size();
    try {
        append_log_entry(write_cache_, entry);
    } catch (...) {
        write_cache_.resize(start); // never let half a line reach the file
        throw;
    }
    if constexpr (detail::kLineEnding.size() > 1) {
        // What text mode did to a message with newlines in it.
        if (std::memchr(write_cache_.data() + start, '\n', write_cache_.size() - start)) [[unlikely]] {
            const std::string line = write_cache_.substr(start);
            write_cache_.resize(start);
            for (const char c : line) {
                if (c == '\n') {
                    write_cache_.append(detail::kLineEnding);
                } else {
                    write_cache_.push_back(c);
                }
            }
        }
    }
    write_cache_.append(detail::kLineEnding);
    const size_t added = write_cache_.size() - start;
    if (write_cache_.size() >= write_cache_size_) {
        write_cached();
    }
    return added;
}

inline FileSink::FileSink(const std::filesystem::path& file_path,
                          TimestampFormatter::Format timestamp_format, std::string&& name)
    : FileSinkBase(file_path, kAppendMode, std::move(name)) {
    set_timestamp_format(timestamp_format);
}

inline FileSink::FileSink(const std::filesystem::path& file_path,
                          const std::string& custom_timestamp_format, std::string&& name)
    : FileSinkBase(file_path, kAppendMode, std::move(name)) {
    set_timestamp_format(custom_timestamp_format);
}

inline void FileSink::write(const LogEntry& entry) {
    if (file_stream_) {
        write_line(entry);
    }
}

namespace detail {

// File naming and moving shared by the rotating sinks, text and encoded.

/// Size of @p path in bytes, or 0 if it does not exist.
inline size_t existing_file_size(const std::filesystem::path& path) noexcept {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    return ec ? 0 : static_cast<size_t>(size);
}

/// "YYYY-MM-DD" of @p time in local time, or empty if it cannot be converted.
inline std::string local_date(time_t time) {
    std::tm tm;
    if (!to_local_tm(time, tm)) {
        return {};
    }
    char date[11];
    std::strftime(date, sizeof(date), "%Y-%m-%d", &tm);
    return date;
}

/// The local date @p path was last written on, or empty if that can't be read.
inline std::string file_write_date(const std::filesystem::path& path) {
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return {};
    }
    const auto system_time = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        written - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
    return local_date(std::chrono::system_clock::to_time_t(system_time));
}

/// @p base with "_<suffix>" before its extension: log.txt and "1" make log_1.txt.
inline std::filesystem::path suffixed_path(const std::filesystem::path& base, const std::string& suffix) {
    return base.parent_path() / (base.stem().string() + "_" + suffix + base.extension().string());
}

/// An indexed file of @p date, e.g. log_2025-08-25_001.txt.
inline std::filesystem::path dated_indexed_path(const std::filesystem::path& base, const std::string& date,
                                                size_t index) {
    char number[24];
    std::snprintf(number, sizeof(number), "%03zu", index);
    return suffixed_path(base, date + "_" + number);
}

/// Rename, or copy and remove when the rename fails (across volumes, for example).
inline void move_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    if (ec) {
        std::filesystem::copy_file(from, to, ec);
        if (!ec) {
            std::filesystem::remove(from, ec);
        }
    }
}

/// Shift RotatingFileSink's files: @p base moves to _1, _1 to _2 and so on.
/// The oldest, _<max_files - 1>, is deleted.
inline void shift_rotated_files(const std::filesystem::path& base, size_t max_files) {
    const auto rotated = [&](size_t index) { return suffixed_path(base, std::to_string(index)); };
    std::error_code ec;
    std::filesystem::remove(rotated(max_files - 1), ec);
    for (size_t i = max_files - 1; i > 0; --i) {
        const auto from = i == 1 ? base : rotated(i - 1);
        if (std::filesystem::exists(from, ec)) {
            move_file(from, rotated(i));
        }
    }
}

/// Make room for another file of @p date, with DailyFileSink's names: the dated
/// file moves to _001, _001 to _002 and so on. The oldest, _<max_files - 1>, is deleted.
inline void shift_dated_files(const std::filesystem::path& base, const std::string& date, size_t max_files) {
    const auto dated = suffixed_path(base, date);
    std::error_code ec;
    if (max_files == 1) {
        std::filesystem::remove(dated, ec); // only the dated file is kept, so the new one replaces it
        return;
    }
    if (max_files == 0) {
        return;
    }
    std::filesystem::remove(dated_indexed_path(base, date, max_files - 1), ec);
    for (size_t i = max_files - 1; i >= 2; --i) {
        const auto from = dated_indexed_path(base, date, i - 1);
        if (std::filesystem::exists(from, ec)) {
            move_file(from, dated_indexed_path(base, date, i));
        }
    }
    if (std::filesystem::exists(dated, ec)) {
        move_file(dated, dated_indexed_path(base, date, 1));
    }
}

/// Move @p base to @p date's name, as a daily sink does at midnight and when it
/// fills up during the day. If a file from earlier that day already has the
/// name, that date's files shift first so the move doesn't overwrite it.
inline void retire_daily_file(const std::filesystem::path& base, const std::string& date, size_t max_files) {
    std::error_code ec;
    if (std::filesystem::exists(suffixed_path(base, date), ec)) {
        shift_dated_files(base, date, max_files);
    }
    if (std::filesystem::exists(base, ec)) {
        move_file(base, suffixed_path(base, date));
    }
}

/// If @p base was last written before today, retire it under that date as
/// midnight would. Returns @p base so a constructor's initializer list can call it.
inline const std::filesystem::path& retire_stale_daily_file(const std::filesystem::path& base, size_t max_files) {
    const std::string written = file_write_date(base);
    if (!written.empty() && written != local_date(std::time(nullptr))) {
        retire_daily_file(base, written, max_files);
    }
    return base;
}

} // namespace detail

inline RotatingFileSink::RotatingFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                                          TimestampFormatter::Format timestamp_format, std::string&& name)
    : FileSink(base_path, timestamp_format, std::move(name)), config_(config), base_path_(base_path),
      current_file_size_(detail::existing_file_size(base_path)) {}

inline RotatingFileSink::RotatingFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                                        const std::string& custom_timestamp_format, std::string&& name)
    : FileSink(base_path, custom_timestamp_format, std::move(name)), config_(config), base_path_(base_path),
      current_file_size_(detail::existing_file_size(base_path)) {}

inline void RotatingFileSink::write(const LogEntry& entry) {
    check_rotation();

    if (file_stream_) {
        current_file_size_ += write_line(entry);
    }
}

inline void RotatingFileSink::check_rotation() {
    if (current_file_size_ >= config_.max_file_size) {
        rotate_files();
    }
}

inline void RotatingFileSink::rotate_files() {
    close_stream();
    detail::shift_rotated_files(base_path_, config_.max_files);
    open_stream(base_path_, kTruncateMode);
    current_file_size_ = 0;
}

// Retire a file left from an earlier date before FileSink opens the path, so
// the sink always starts on today's file.
inline DailyFileSink::DailyFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                                    TimestampFormatter::Format timestamp_format, std::string&& name)
    : FileSink(detail::retire_stale_daily_file(base_path, config.max_files), timestamp_format, std::move(name)),
      config_(config), base_path_(base_path), current_date_(get_date_string()),
      current_file_size_(detail::existing_file_size(base_path)) {}

inline DailyFileSink::DailyFileSink(const std::filesystem::path& base_path, const RotationConfig& config,
                                  const std::string& custom_timestamp_format, std::string&& name)
    : FileSink(detail::retire_stale_daily_file(base_path, config.max_files), custom_timestamp_format,
               std::move(name)),
      config_(config), base_path_(base_path), current_date_(get_date_string()),
      current_file_size_(detail::existing_file_size(base_path)) {}

inline void DailyFileSink::write(const LogEntry& entry) {
    check_rotation();

    if (file_stream_) {
        current_file_size_ += write_line(entry);
    }
}

inline void DailyFileSink::check_rotation() {
    std::string today = get_date_string();

    // Date-based rotation: the file retires under the date it was written on.
    if (today != current_date_) {
        rotate_daily_files();
        current_date_ = today;
    }

    // Size-based rotation
    if (config_.max_file_size && current_file_size_ >= config_.max_file_size) {
        rotate_daily_files();
    }
}

inline void DailyFileSink::rotate_files_for_date(const std::string& date) {
    detail::shift_dated_files(base_path_, date, config_.max_files);
}

inline void DailyFileSink::rotate_daily_files() {
    close_stream();
    detail::retire_daily_file(base_path_, current_date_, config_.max_files);
    open_stream(base_path_, kTruncateMode);
    if (!file_stream_) {
        throw std::runtime_error("Failed to reopen daily log file: " + base_path_.string());
    }
    current_file_size_ = 0;
}

inline std::filesystem::path DailyFileSink::get_daily_filename() const {
    return get_dated_filename(get_date_string());
}

inline std::filesystem::path DailyFileSink::get_dated_filename(const std::string& date) const {
    return detail::suffixed_path(base_path_, date);
}

inline std::filesystem::path DailyFileSink::get_dated_indexed_filename(const std::string& date, size_t index) const {
    return detail::dated_indexed_path(base_path_, date, index);
}

inline std::string DailyFileSink::get_date_string() const {
    const std::string date = detail::local_date(std::time(nullptr));
    return date.empty() ? "1970-01-01" : date; // fallback date
}

inline BinarySink::BinarySink(const std::filesystem::path& file_path, std::string&& name)
    // std::ios::binary is what keeps Windows from expanding a 0x0A byte in the
    // payload into CR LF, which would corrupt every record after it.
    : FileSinkBase(file_path, std::ios::binary | std::ios::app, std::move(name)) {
    // A binary sink can only write binary payloads, so broadcast text entries
    // would be dropped anyway. Opt out with set_dedicated(false).
    set_dedicated(true);
}

inline void BinarySink::write(const LogEntry& entry) {
    if (!file_stream_) {
        return;
    }
    for (uint8_t i = 0; i < entry.arg_count; ++i) {
        const LogArgument& arg = entry.args[i];
        if (arg.type != ArgType::BLOB) {
            continue;
        }
        const auto payload = view_binary(arg.value.dynamic_str);
        if (!payload.empty()) {
            write_payload(payload.data(), payload.size());
        }
    }
}

inline void BinarySink::write_payload(const std::byte* data, size_t size) {
    file_stream_.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    bytes_written_.fetch_add(size, std::memory_order_relaxed);
}

namespace detail {

inline uint64_t text_table::hash(std::string_view text) noexcept {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ text.size();
    const char* p = text.data();
    size_t n = text.size();
    for (; n >= 8; p += 8, n -= 8) {
        uint64_t word;
        std::memcpy(&word, p, 8);
        h = (h ^ word) * 0xBF58476D1CE4E5B9ull;
        h ^= h >> 29;
    }
    if (n != 0) {
        uint64_t tail = 0;
        std::memcpy(&tail, p, n);
        h = (h ^ tail) * 0x94D049BB133111EBull;
    }
    return h ^ (h >> 32);
}

SLICK_LOGGER_NOINLINE inline uint32_t text_table::intern_slow(const char* data, size_t size, hint& h, bool& added) {
    const std::string_view text{data, size};
    added = false;
    const uint64_t key = hash(text);
    if (!slots_.empty()) {
        const size_t mask = slots_.size() - 1;
        for (size_t i = key & mask; slots_[i].id != 0; i = (i + 1) & mask) {
            const slot& s = slots_[i];
            if (s.hash == key && s.size == text.size() && same(s.copy, text)) {
                h = {text.data(), s.copy, s.size, s.id};
                return s.id;
            }
        }
    }
    if (used_ + text.size() + kOverheadPerText > limit_) {
        return 0; // full: inline
    }
    if ((count_ + 1) * 2 > slots_.size()) {
        std::vector<slot> old(std::max<size_t>(slots_.size() * 2, 256));
        old.swap(slots_);
        for (const slot& s : old) {
            if (s.id != 0) {
                insert(s);
            }
        }
    }
    const slot s{key, store(text), static_cast<uint32_t>(text.size()), next_id_++};
    insert(s);
    ++count_;
    used_ += text.size() + kOverheadPerText;
    h = {text.data(), s.copy, s.size, s.id};
    added = true;
    return s.id;
}

inline const char* text_table::store(std::string_view text) {
    if (text.size() > block_left_) {
        const size_t size = std::max(text.size(), kBlockSize);
        blocks_.push_back(std::make_unique_for_overwrite<char[]>(size));
        block_at_ = blocks_.back().get();
        block_left_ = size;
    }
    char* const copy = block_at_;
    if (!text.empty()) {
        std::memcpy(copy, text.data(), text.size());
    }
    block_at_ += text.size();
    block_left_ -= text.size();
    return copy;
}

inline void text_table::insert(const slot& s) noexcept {
    const size_t mask = slots_.size() - 1;
    size_t i = s.hash & mask;
    while (slots_[i].id != 0) {
        i = (i + 1) & mask;
    }
    slots_[i] = s;
}

/// Writes an encoded record through a pointer the caller made room behind.
struct record_cursor {
    char* at;

    template<typename T>
    SLICK_LOGGER_FORCE_INLINE void put(T value) noexcept {
        std::memcpy(at, &value, sizeof(T));
        at += sizeof(T);
    }
    SLICK_LOGGER_FORCE_INLINE void put_bytes(const char* data, size_t size) noexcept {
        if (size != 0) {
            std::memcpy(at, data, size);
        }
        at += size;
    }
};

/// The bytes of a string or BLOB argument, as an encoded entry carries them.
inline std::string_view encoded_text_arg(const LogArgument& arg) noexcept {
    if (arg.type == ArgType::STRING_LITERAL) {
        const char* const text = arg.value.literal_ptr;
        return text ? std::string_view{text} : std::string_view{};
    }
    if (arg.type == ArgType::STRING_DYNAMIC) {
        return view_string_ref(arg.value.dynamic_str);
    }
    if (arg.type == ArgType::BLOB) {
        const auto bytes = view_binary(arg.value.dynamic_str);
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }
    return {};
}

} // namespace detail

inline EncodedFileSink::EncodedFileSink(const std::filesystem::path& file_path, std::string&& name)
    // Binary, or Windows would expand every 0x0A byte into CR LF.
    : FileSinkBase(file_path, std::ios::binary | std::ios::app, std::move(name)),
      file_bytes_(detail::existing_file_size(file_path)) {
    write_header();
}

inline void EncodedFileSink::write_header() {
    detail::record_cursor out{reserve(detail::kEncodedHeaderSize)};
    out.put(detail::kEncodedHeader);
    out.put_bytes(detail::kEncodedMagic, sizeof(detail::kEncodedMagic));
    out.put(detail::kEncodedVersion);
    out.put(uint16_t{0});
    out.put(detail::kEncodedByteOrder);
    used_ = static_cast<size_t>(out.at - buffer_.data());
}

inline EncodedFileSink::~EncodedFileSink() {
    drain();
}

inline void EncodedFileSink::flush() {
    drain();
    FileSinkBase::flush();
}

SLICK_LOGGER_NOINLINE inline void EncodedFileSink::drain() {
    if (used_ != 0) {
        // A failed stream drops the batch, as FileSinkBase::write_cached() does.
        file_stream_.write(buffer_.data(), static_cast<std::streamsize>(used_));
        file_bytes_ += used_;
        used_ = 0;
    }
}

SLICK_LOGGER_NOINLINE inline void EncodedFileSink::grow(size_t size) {
    // A full cache and the record that crosses it, zero-filled once.
    buffer_.resize(std::max({buffer_.size() * 2, used_ + size, write_cache_size_ + 4096}));
}

SLICK_LOGGER_NOINLINE inline void EncodedFileSink::write_text(uint32_t id, const char* data, size_t size) {
    detail::record_cursor out{reserve(1 + 4 + 4 + size)};
    out.put(detail::kEncodedText);
    out.put(id);
    out.put(static_cast<uint32_t>(size));
    out.put_bytes(data, size);
    used_ = static_cast<size_t>(out.at - buffer_.data());
}

inline void EncodedFileSink::write(const LogEntry& entry) {
    // No check of the stream here: a failed one drops the buffer in drain(), and
    // reaching its state through ofstream's virtual base costs every entry.
    // Texts first: an entry refers only to ids defined ahead of it.
    const std::string_view format = view_string_ref(entry.format);
    const uint32_t format_id = text_id(format);
    const bool located = has_source_location(entry);
    const std::string_view file = located ? view_string_ref(entry.file) : std::string_view{};
    const uint32_t file_id = located ? text_id(file) : 0;
    // Local mode has no tag: skip the scan when its first byte says so.
    const size_t tag_size = entry.tag[0] != '\0' ? detail::tag_length(entry.tag) : 0;
    const uint32_t pid = entry.pid;
    const bool process = pid != 0 || tag_size != 0;
    const uint8_t arg_count = std::min<uint8_t>(entry.arg_count, SLICK_LOGGER_MAX_ARGS);

    // The most the entry takes: per argument its type and 8 bytes (a scalar is
    // copied whole and trimmed to its size), plus a string's bytes. The sizes
    // are summed, not kept: a local array costs MSVC a stack cookie check.
    size_t bound = 1 + 3 + 8 + 4 + 4 + (format_id ? 0 : 4 + format.size()) +
                   (located ? 8 + (file_id ? 0 : 4 + file.size()) : 0) + (process ? 5 + tag_size : 0) +
                   size_t{arg_count} * (1 + 8);
    for (uint8_t i = 0; i < arg_count; ++i) {
        const LogArgument& arg = entry.args[i];
        if (detail::encoded_arg_bytes(arg.type) == 0) {
            bound += detail::encoded_text_arg(arg).size(); // its u32 size is inside the 8 counted
        }
    }

    detail::record_cursor out{reserve(bound)};
    out.put(detail::kEncodedEntry);
    out.put(static_cast<uint8_t>(entry.level));
    out.put(static_cast<uint8_t>((located ? detail::kEncodedLocated : 0) | (process ? detail::kEncodedProcess : 0)));
    out.put(arg_count);
    out.put(entry.timestamp);
    out.put(entry.thread_id);
    const auto put_text = [&](uint32_t id, std::string_view text) {
        out.put(id);
        if (id == 0) {
            out.put(static_cast<uint32_t>(text.size()));
            out.put_bytes(text.data(), text.size());
        }
    };
    put_text(format_id, format);
    if (located) {
        put_text(file_id, file);
        out.put(entry.line);
    }
    if (process) {
        out.put(pid);
        out.put(static_cast<uint8_t>(tag_size));
        out.put_bytes(entry.tag, tag_size);
    }
    for (uint8_t i = 0; i < arg_count; ++i) {
        const LogArgument& arg = entry.args[i];
        out.put(static_cast<uint8_t>(arg.type));
        if (const uint8_t bytes = detail::encoded_arg_bytes(arg.type)) [[likely]] {
            std::memcpy(out.at, &arg.value, 8); // one move whatever the size
            out.at += bytes;
            continue;
        }
        if (arg.type == ArgType::WCHAR) { // 2 bytes on Windows, 4 elsewhere
            out.put(static_cast<uint32_t>(arg.value.wc));
        } else if (arg.type == ArgType::PTR) {
            out.put(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(arg.value.ptr)));
        } else {
            const std::string_view text = detail::encoded_text_arg(arg);
            out.put(static_cast<uint32_t>(text.size()));
            out.put_bytes(text.data(), text.size());
        }
    }
    used_ = static_cast<size_t>(out.at - buffer_.data());
    if (used_ >= write_cache_size_) {
        drain();
    }
}

inline RotatingEncodedFileSink::RotatingEncodedFileSink(const std::filesystem::path& base_path,
                                                        const RotationConfig& config, std::string&& name)
    : EncodedFileSink(base_path, std::move(name)), config_(config) {}

inline void RotatingEncodedFileSink::write(const LogEntry& entry) {
    if (file_size() >= config_.max_file_size) [[unlikely]] {
        restart_file([this] { detail::shift_rotated_files(file_path_, config_.max_files); });
    }
    EncodedFileSink::write(entry);
}

// Retire a file left from an earlier date before the base class opens the
// path, so the sink always starts on today's file.
inline DailyEncodedFileSink::DailyEncodedFileSink(const std::filesystem::path& base_path,
                                                  const RotationConfig& config, std::string&& name)
    : EncodedFileSink(detail::retire_stale_daily_file(base_path, config.max_files), std::move(name)),
      config_(config) {
    start_date(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::system_clock::now().time_since_epoch())
                                         .count()));
}

inline void DailyEncodedFileSink::start_date(uint64_t timestamp) {
    const auto seconds = static_cast<time_t>(timestamp / 1'000'000'000);
    date_ = detail::local_date(seconds);
    std::tm tm;
    if (date_.empty() || !detail::to_local_tm(seconds, tm)) {
        date_ = "1970-01-01";
        next_day_ = UINT64_MAX; // date unknown, so never switch files
        return;
    }
    tm.tm_mday += 1; // mktime() normalizes this to the next local midnight, DST included
    tm.tm_hour = 0;
    tm.tm_min = 0;
    tm.tm_sec = 0;
    tm.tm_isdst = -1;
    const time_t next = std::mktime(&tm);
    next_day_ = next < 0 ? UINT64_MAX : static_cast<uint64_t>(next) * 1'000'000'000;
}

inline void DailyEncodedFileSink::write(const LogEntry& entry) {
    const uint64_t timestamp = entry.timestamp;
    if (timestamp >= next_day_ || (config_.max_file_size && file_size() >= config_.max_file_size)) [[unlikely]] {
        rotate(timestamp);
    }
    EncodedFileSink::write(entry);
}

inline void DailyEncodedFileSink::rotate(uint64_t timestamp) {
    // Like DailyFileSink, retire the file under the date it was written on.
    restart_file([this] { detail::retire_daily_file(file_path_, date_, config_.max_files); });
    if (timestamp >= next_day_) {
        start_date(timestamp);
    }
}

inline EncodedLogReader::EncodedLogReader(const std::filesystem::path& path)
    : file_(path, std::ios::binary), buffer_(size_t{1} << 20) {
    if (!file_) {
        throw std::runtime_error("Failed to open encoded log: " + path.string());
    }
    char kind = 0;
    if (!read(kind)) {
        return; // empty: no entries
    }
    if (kind != detail::kEncodedHeader || !read_header()) {
        throw std::runtime_error(path.string() + ": " +
                                 (error_.empty() ? std::string("not a file written by EncodedFileSink") : error_));
    }
}

inline bool EncodedLogReader::fill(size_t size) {
    if (end_ - pos_ >= size) [[likely]] {
        return true;
    }
    std::memmove(buffer_.data(), buffer_.data() + pos_, end_ - pos_);
    end_ -= pos_;
    pos_ = 0;
    if (buffer_.size() < size) {
        buffer_.resize(std::max(size, buffer_.size() * 2));
    }
    while (end_ < size && file_) {
        file_.read(buffer_.data() + end_, static_cast<std::streamsize>(buffer_.size() - end_));
        end_ += static_cast<size_t>(file_.gcount());
    }
    return end_ >= size;
}

template<typename T>
inline bool EncodedLogReader::read(T& value) {
    if (!fill(sizeof(T))) {
        return false;
    }
    std::memcpy(&value, buffer_.data() + pos_, sizeof(T));
    pos_ += sizeof(T);
    consumed_ += sizeof(T);
    return true;
}

inline bool EncodedLogReader::read_text(std::string& out) {
    static constexpr uint32_t kMaxText = uint32_t{1} << 26; // past this the file is corrupt
    uint32_t size = 0;
    if (!read(size)) {
        return false;
    }
    if (size > kMaxText) {
        return fail("a text of " + std::to_string(size) + " bytes at offset " + std::to_string(consumed_ - 4));
    }
    if (!fill(size)) {
        return false;
    }
    out.append(buffer_.data() + pos_, size);
    pos_ += size;
    consumed_ += size;
    return true;
}

inline bool EncodedLogReader::fail(std::string why) {
    if (error_.empty()) {
        error_ = std::move(why);
    }
    return false;
}

inline bool EncodedLogReader::read_header() {
    char magic[sizeof(detail::kEncodedMagic)];
    uint16_t version = 0;
    uint16_t reserved = 0;
    uint32_t byte_order = 0;
    if (!read(magic) || !read(version) || !read(reserved) || !read(byte_order)) {
        return false;
    }
    if (std::memcmp(magic, detail::kEncodedMagic, sizeof(magic)) != 0) {
        return fail("not a file written by EncodedFileSink");
    }
    if (byte_order != detail::kEncodedByteOrder) {
        return fail("written on a machine of the other byte order");
    }
    if (version == 0 || version > detail::kEncodedVersion) {
        return fail("format version " + std::to_string(version) + ", this build reads up to " +
                    std::to_string(detail::kEncodedVersion));
    }
    texts_.clear(); // a new session numbers its texts from 1 again
    return true;
}

inline bool EncodedLogReader::read_definition() {
    uint32_t id = 0;
    if (!read(id)) {
        return false;
    }
    if (id != texts_.size() + 1) {
        return fail("text " + std::to_string(id) + " out of order at offset " + std::to_string(consumed_ - 4));
    }
    texts_.emplace_back();
    return read_text(texts_.back());
}

inline bool EncodedLogReader::read_entry() {
    uint8_t level = 0;
    uint8_t bits = 0;
    uint8_t arg_count = 0;
    uint64_t timestamp = 0;
    uint32_t thread_id = 0;
    if (!read(level) || !read(bits) || !read(arg_count) || !read(timestamp) || !read(thread_id)) {
        return false;
    }
    if (level >= static_cast<uint8_t>(LogLevel::L_OFF)) {
        return fail("an entry at level " + std::to_string(level));
    }
    if (arg_count > SLICK_LOGGER_MAX_ARGS) {
        return fail("an entry with " + std::to_string(arg_count) + " arguments, past SLICK_LOGGER_MAX_ARGS (" +
                    std::to_string(SLICK_LOGGER_MAX_ARGS) + ") in this build");
    }
    LogEntry& e = entry_;
    e = LogEntry{};
    e.timestamp = timestamp;
    e.thread_id = thread_id;
    e.level = static_cast<LogLevel>(level);
    e.arg_count = arg_count;

    // Inline texts and arguments go to strings_, which may move as it grows,
    // so their addresses are set once the whole entry is in.
    struct pending {
        int target; // -2 format, -1 file, else the argument
        size_t offset;
        uint32_t size;
    };
    pending pendings[SLICK_LOGGER_MAX_ARGS + 2];
    size_t pending_count = 0;
    strings_.clear();
    const auto read_inline = [&](int target) {
        const size_t offset = strings_.size();
        if (!read_text(strings_)) {
            return false;
        }
        pendings[pending_count++] = {target, offset, static_cast<uint32_t>(strings_.size() - offset)};
        strings_.push_back('\0'); // a literal is read up to its NUL
        return true;
    };
    const auto read_ref = [&](StringRef& ref, int target, bool& interned) {
        uint32_t id = 0;
        if (!read(id)) {
            return false;
        }
        interned = id != 0;
        if (id == 0) {
            return read_inline(target);
        }
        if (id > texts_.size()) {
            return fail("an unknown text " + std::to_string(id) + " at offset " + std::to_string(consumed_ - 4));
        }
        const std::string& text = texts_[id - 1];
        ref = StringRef{{text.c_str()}, static_cast<uint32_t>(text.size())};
        return true;
    };

    bool interned = false;
    if (!read_ref(e.format, -2, interned)) {
        return false;
    }
    if (interned) {
        // Fixed while this reader lives, so its parse can be kept: see message_formats.
        e.flags |= kEntryStaticFormat;
    }
    if (bits & detail::kEncodedLocated) {
        bool unused = false;
        uint32_t line = 0;
        if (!read_ref(e.file, -1, unused) || !read(line)) {
            return false;
        }
        e.line = line;
        e.flags |= kEntryHasSourceLocation;
    }
    if (bits & detail::kEncodedProcess) {
        uint32_t pid = 0;
        uint8_t tag_size = 0;
        if (!read(pid) || !read(tag_size)) {
            return false;
        }
        if (tag_size > SLICK_LOGGER_TAG_SIZE) {
            return fail("a process tag of " + std::to_string(tag_size) + " bytes");
        }
        if (!fill(tag_size)) {
            return false;
        }
        std::memcpy(e.tag, buffer_.data() + pos_, tag_size);
        pos_ += tag_size;
        consumed_ += tag_size;
        e.pid = pid;
    }
    for (uint8_t i = 0; i < arg_count; ++i) {
        uint8_t type = 0;
        if (!read(type)) {
            return false;
        }
        if (type > static_cast<uint8_t>(ArgType::BLOB)) {
            return fail("an argument of unknown type " + std::to_string(type));
        }
        LogArgument& arg = e.args[i];
        arg.type = static_cast<ArgType>(type);
        if (const uint8_t size = detail::encoded_arg_bytes(arg.type)) {
            if (!fill(size)) {
                return false;
            }
            std::memcpy(reinterpret_cast<char*>(&arg.value), buffer_.data() + pos_, size);
            pos_ += size;
            consumed_ += size;
            continue;
        }
        switch (arg.type) {
        case ArgType::WCHAR: {
            uint32_t wc = 0;
            if (!read(wc)) {
                return false;
            }
            arg.value.wc = static_cast<wchar_t>(wc);
            continue;
        }
        case ArgType::PTR: {
            uint64_t ptr = 0;
            if (!read(ptr)) {
                return false;
            }
            arg.value.ptr = reinterpret_cast<void*>(static_cast<uintptr_t>(ptr));
            continue;
        }
        default: // STRING_LITERAL, STRING_DYNAMIC, BLOB
            if (!read_inline(i)) {
                return false;
            }
            continue;
        }
    }
    for (size_t i = 0; i < pending_count; ++i) {
        const pending& p = pendings[i];
        const StringRef ref{{strings_.data() + p.offset}, p.size};
        if (p.target == -2) {
            e.format = ref;
        } else if (p.target == -1) {
            e.file = ref;
        } else if (e.args[p.target].type == ArgType::STRING_LITERAL) {
            e.args[p.target].value.literal_ptr = ref.ptr;
        } else {
            e.args[p.target].value.dynamic_str = ref;
        }
    }
    return true;
}

inline const LogEntry* EncodedLogReader::next() {
    while (error_.empty()) {
        const uint64_t start = consumed_;
        char kind = 0;
        if (!read(kind)) {
            return nullptr; // the end, between records
        }
        bool complete = false;
        if (kind == detail::kEncodedEntry) {
            if (read_entry()) {
                return &entry_;
            }
        } else if (kind == detail::kEncodedText) {
            complete = read_definition();
        } else if (kind == detail::kEncodedHeader) {
            complete = read_header();
        } else {
            fail("an unknown record at offset " + std::to_string(start));
        }
        if (!complete) {
            fail("the record at offset " + std::to_string(start) + " is cut short");
        }
    }
    return nullptr;
}

inline Logger& Logger::instance() {
    return *override_instance_.load(std::memory_order_acquire);
}

inline Logger Logger::instance_;
inline std::atomic<Logger*> Logger::override_instance_{&Logger::instance_};

inline void Logger::set_instance(Logger* logger) noexcept {
    override_instance_.store(logger, std::memory_order_release);
}

inline void Logger::clear_instance_override() noexcept {
    override_instance_.store(&instance_, std::memory_order_release);
}

inline LogStats Logger::stats_snapshot() const noexcept {
    const std::shared_ptr<const LogStats> latest =
        stats_latest_.load(std::memory_order_acquire);
    return latest ? *latest : LogStats{};
}

inline void Logger::publish_stats(const LogStats& stats) noexcept {
    // Each report publishes a fresh, immutable LogStats and swaps the pointer, so
    // a reader is never looking at storage the statistics thread is writing.
    //
    // A seqlock over a shared LogStats would be cheaper, but by the letter of the
    // memory model it is a data race: the reader copies the payload while the
    // writer assigns it, and only afterwards learns the generation moved. That is
    // undefined behavior no fence can repair. One allocation per reporting
    // interval (once a second by default), off the logging path, is a small
    // price for a snapshot with no race at all.
    try {
        stats_latest_.store(std::make_shared<const LogStats>(stats),
                            std::memory_order_release);
    } catch (const std::bad_alloc&) {
        // Keep the previous snapshot rather than terminating a background thread.
    }
}

inline void Logger::accumulate_stats_sample() noexcept {
    if (!log_queue_) {
        return;
    }
    // Consumed first: the two loads are not atomic together, and loading the
    // producer cursor second makes it the fresher of the pair, so the common case
    // needs no clamp. The clamp below still covers the reverse ordering.
    uint64_t consumed = read_index_.load(std::memory_order_relaxed);
    uint64_t produced = log_queue_->initial_reading_index();
    if (thread_rings_ || registry_) {
        const ring_totals rings = thread_ring_totals();
        consumed += rings.consumed;
        produced += rings.produced;
    }
    const uint64_t depth = produced > consumed ? produced - consumed : 0;

    if (depth > stats_depth_max_) {
        stats_depth_max_ = depth;
    }
    stats_depth_sum_ += depth;
    ++stats_sample_count_;

    // The string ring is a gauge too, and is invisible to a once-per-report read
    // for the same reason the depth is: by the time a report lands, the burst
    // that backed the ring up has usually drained. Sampling it costs three
    // relaxed loads (the writer's read cursor and the two ring cursors), so it is
    // cheap enough to run on the tick.
    if (mode_ == QueueMode::SharedProducer) {
        return; // no local reader, so there is no frontier to measure against
    }
    LogStats probe;
    if (sample_string_occupancy(probe)) {
        stats_string_seen_ = true;
        stats_string_last_ = probe.string_inflight_bytes;
        if (probe.string_inflight_bytes > stats_string_inflight_max_) {
            stats_string_inflight_max_ = probe.string_inflight_bytes;
        }
    }
}

inline void Logger::advance_string_frontier() noexcept {
    // Called by the writer once per drained batch, with the batch already
    // dispatched. Implements the cursor-pair rule described at
    // stats_string_frontier_: hold one (entry cursor, string cursor) snapshot and
    // promote the string half only once the read cursor has passed the entry half.
    if (!stats_gen_open_) {
        // The read order is the proof. R is read first: every entry with a slot
        // below R had already taken that slot, and a producer reserves its string
        // before it takes a slot, so every one of those strings was reserved
        // before R was read, and therefore before S, which is read after it. So
        // "all slots below R drained" means "everything below S consumed".
        // Reading S first would let a slot below R reserve a string above S in
        // between, and the promotion would free bytes still in use.
        stats_gen_entry_ = log_queue_->initial_reading_index();
        stats_gen_string_ = string_queue_->initial_reading_index();
        // A thread ring's record holding strings below S raised its ring's mark
        // and the epoch before reserving them, then fenced: with S read, this
        // fence makes both visible. The marks are scanned only when it moved.
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint64_t epoch = string_epoch_->load(std::memory_order_relaxed);
        if (epoch != stats_seen_epoch_) {
            try {
                if (remote_) {
                    attach_new_producers(); // the mark may be a producer's not attached yet
                }
                stats_gen_rings_.clear();
                const auto note = [this](const detail::producer_ring* ring) {
                    const uint64_t end = ring->shared_strings_end();
                    if (end > ring->released()) {
                        stats_gen_rings_.emplace_back(ring, end);
                    }
                };
                const uint32_t used = ring_slots_used_.load(std::memory_order_acquire);
                for (uint32_t i = 0; i < used; ++i) {
                    if (const detail::producer_ring* ring = ring_slots_[i].ring.load(std::memory_order_acquire)) {
                        note(ring);
                    }
                }
                for (const detail::ring_view* view : remote_views_) {
                    note(view->ring);
                }
                stats_seen_epoch_ = epoch;
            } catch (...) {
                return; // no snapshot, so the frontier holds: the safe direction
            }
        }
        stats_gen_open_ = true;
    }
    // Noted rings the writer has drained past their mark. A producer may lower a
    // mark it overestimated, so the current one counts too.
    while (!stats_gen_rings_.empty()) {
        const auto& [ring, end] = stats_gen_rings_.back();
        if (ring->released() < std::min(end, ring->shared_strings_end())) {
            break;
        }
        stats_gen_rings_.pop_back();
    }
    // read_index_ is this thread's own cursor, already advanced past the batch
    // just written, so a relaxed load sees the writer's own last store.
    if (stats_gen_rings_.empty() && read_index_.load(std::memory_order_relaxed) >= stats_gen_entry_) {
        stats_string_frontier_.store(stats_gen_string_, std::memory_order_relaxed);
        stats_gen_open_ = false;
    }
}

inline bool Logger::sample_string_occupancy(LogStats& stats) noexcept {
    if (!log_queue_ || !string_queue_) {
        return false;
    }
    const uint64_t capacity = string_queue_->size();
    if (capacity == 0) {
        return false;
    }

    // The entry ring's reservation cursor is not a publication boundary: a producer
    // reserves a slot, then fills it, then publishes. Reading a slot off that
    // cursor would race the fill and yield torn data, so the statistics thread
    // never touches the entry ring directly. The writer thread instead publishes
    // the frontier below, taken from an entry read() has already handed it.
    const auto rings_drained = [this]() noexcept {
        if (registry_) {
            // A collector cannot see a producer it has not attached, and its ring
            // totals are a scan old: only its frontier knows. See advance_string_frontier().
            return false;
        }
        if (!thread_rings_) {
            return true;
        }
        const ring_totals rings = thread_ring_totals(); // a ring record may hold strings here too
        return rings.consumed >= rings.produced;
    };
    if (read_index_.load(std::memory_order_relaxed) >= log_queue_->initial_reading_index() && rings_drained()) {
        // Nothing outstanding, so nothing in the string ring is still needed.
        // This zero is a measurement, and reporting it as invalid would hide the
        // healthiest state the pipeline has.
        stats.string_inflight_bytes = 0;
        stats.string_pct = 0.0;
        stats.string_pct_valid = true;
        return true;
    }

    // Everything from the frontier to the write cursor is still outstanding. The
    // frontier starts life at the ring cursor start() saw, so there is always a
    // floor to measure from: before the writer has confirmed a single drain,
    // nothing has been consumed, and the whole span since start is in flight.
    // Reporting it as unknown would blank the row exactly while a startup burst
    // was filling the ring.
    const uint64_t watermark = stats_string_frontier_.load(std::memory_order_relaxed);
    const uint64_t write_cursor = string_queue_->initial_reading_index();
    // An absolute reserve index in both modes, so the span is a plain
    // subtraction. Keeping it absolute is what lets an exactly full ring read as
    // capacity instead of aliasing to zero, and makes an overrun visible as a
    // distance past capacity rather than silently folding back into range.
    uint64_t behind = write_cursor > watermark ? write_cursor - watermark : 0;
    if (behind > capacity) {
        behind = capacity;
    }

    stats.string_inflight_bytes = behind;
    stats.string_pct = std::min(
        100.0, static_cast<double>(behind) * 100.0 / static_cast<double>(capacity));
    stats.string_pct_valid = true;
    return true;
}
inline LogStats Logger::sample_stats() noexcept {
    LogStats stats;
    // The entries' own clock, so a sample lines up with the lines it describes.
    stats.timestamp_ns = current_timestamp();
    stats.sample_count = stats_sample_count_;

    if (!log_queue_ || !string_queue_) {
        return stats;
    }

    uint64_t consumed = read_index_.load(std::memory_order_relaxed);
    uint64_t produced = log_queue_->initial_reading_index();
    ring_totals rings;
    if (thread_rings_ || registry_) {
        rings = thread_ring_totals();
        consumed += rings.consumed;
        produced += rings.produced;
    }
    stats.thread_ring_count = rings.rings;
    const uint64_t depth = produced > consumed ? produced - consumed : 0;
    const uint64_t entry_capacity = log_queue_->size();
    // A shared-memory producer has no writer thread, so read_index_ never advances
    // and anything derived from it would be meaningless. Report those as zero, the
    // same reasoning flush() uses to return early in that mode.
    const bool has_reader = (mode_ != QueueMode::SharedProducer);

    stats.entries_produced = produced;
    stats.entries_consumed = has_reader ? consumed : 0;
    stats.entry_queue_depth = has_reader ? depth : 0;
    // The report-time reading is a sample too, and is taken after the last tick,
    // so fold it in. Otherwise the "peak" could come out below the value in the
    // same row.
    stats.entry_queue_depth_max = has_reader ? std::max(stats_depth_max_, depth) : 0;
    stats.entry_queue_capacity = static_cast<uint32_t>(entry_capacity);
    if (has_reader && stats_sample_count_ != 0) {
        stats.entry_queue_depth_mean =
            static_cast<double>(stats_depth_sum_) / static_cast<double>(stats_sample_count_);
    }
    if (has_reader && entry_capacity != 0) {
        const double capacity_d = static_cast<double>(entry_capacity);
        stats.entry_queue_pct =
            std::min(100.0, static_cast<double>(depth) * 100.0 / capacity_d);
        stats.entry_queue_pct_max = std::min(
            100.0, static_cast<double>(stats.entry_queue_depth_max) * 100.0 / capacity_d);
    }

    const uint64_t string_capacity = string_queue_->size();
    stats.string_bytes_written = string_queue_->initial_reading_index();
    stats.string_buffer_capacity = static_cast<uint32_t>(string_capacity);
    // Plus the entries the writer read but discarded as torn: they too were
    // overwritten before it could use them, just mid-read rather than before it.
    stats.entry_loss_count =
        log_queue_->loss_count() + torn_entry_count_.load(std::memory_order_relaxed) +
        rings.dropped; // counted whatever kLossDetectionEnabled says: it costs the drop path only
    stats.string_loss_count = string_queue_->loss_count();

    if (has_reader) {
        // string_pct_valid covers the whole row, point value and peak alike. A row
        // whose ticks never resolved a frontier reports unknown rather than a
        // confident zero: a zero peak would read as "no pressure" at exactly the
        // moment the ring might be filling unobserved.
        if (sample_string_occupancy(stats)) {
            stats_string_seen_ = true;
            stats_string_last_ = stats.string_inflight_bytes;
        } else if (stats_string_seen_) {
            // This read found nothing, but a tick in this interval did. Report
            // that rather than the previous interval's, which is staler.
            stats.string_inflight_bytes = stats_string_last_;
            stats.string_pct_valid = true;
        } else {
            // Nothing seen at all this interval; carry the last known value so a
            // consumer sees the previous reading rather than a spurious zero.
            stats.string_inflight_bytes = stats_previous_.string_inflight_bytes;
            stats.string_pct_valid = false;
        }

        if (stats.string_pct_valid) {
            // The peak comes from the oversampling ticks, which catch the bursts a
            // single point sample misses.
            stats.string_inflight_bytes_max =
                std::max(stats_string_inflight_max_, stats.string_inflight_bytes);
        }
        if (string_capacity != 0) {
            const double capacity_d = static_cast<double>(string_capacity);
            stats.string_pct = std::min(
                100.0, static_cast<double>(stats.string_inflight_bytes) * 100.0 / capacity_d);
            stats.string_pct_max = std::min(
                100.0,
                static_cast<double>(stats.string_inflight_bytes_max) * 100.0 / capacity_d);
        }
    }

    if (stats_has_previous_) {
        const double elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - stats_last_report_).count();
        stats.interval_sec = elapsed;
        if (elapsed > 0.0) {
            // Deltas over the measured elapsed time, so a late wake-up shifts when
            // a sample lands but never distorts the rate it reports.
            const auto delta = [](uint64_t now_v, uint64_t then_v) noexcept -> double {
                return now_v > then_v ? static_cast<double>(now_v - then_v) : 0.0;
            };
            const double bytes =
                delta(stats.string_bytes_written, stats_previous_.string_bytes_written);
            stats.produced_per_sec =
                delta(stats.entries_produced, stats_previous_.entries_produced) / elapsed;
            stats.consumed_per_sec =
                delta(stats.entries_consumed, stats_previous_.entries_consumed) / elapsed;
            stats.string_bytes_per_sec = bytes / elapsed;
            if (string_capacity != 0) {
                const double capacity_d = static_cast<double>(string_capacity);
                stats.string_turnover_pct = bytes * 100.0 / capacity_d;
                stats.string_wraps_per_sec = bytes / capacity_d / elapsed;
            }
        }
    }
    return stats;
}

inline void Logger::stats_thread_func() {
    using clock = std::chrono::steady_clock;
    const auto tick = std::chrono::milliseconds(stats_sample_interval_ms_);
    const auto report_every = std::chrono::milliseconds(stats_interval_ms_);

    stats_last_report_ = clock::now();
    auto next_report = stats_last_report_ + report_every;

    while (running_.load(std::memory_order_relaxed)) {
        // Sleeping one tick at a time is what keeps shutdown prompt: atomic::wait
        // has no timeout in C++20, and a condition variable would need a mutex the
        // rest of this logger does without. The tick doubles as the oversampling
        // rate, so shutdown latency and gauge fidelity come from one knob.
        std::this_thread::sleep_for(tick);
        if (!running_.load(std::memory_order_relaxed)) {
            break;
        }
        accumulate_stats_sample();

        const auto now = clock::now();
        if (now < next_report) {
            continue;
        }
        const LogStats stats = sample_stats();
        publish_stats(stats);
        write_stats_row(stats);

        stats_previous_ = stats;
        stats_has_previous_ = true;
        stats_last_report_ = now;
        stats_depth_max_ = 0;
        stats_depth_sum_ = 0;
        stats_sample_count_ = 0;
        stats_string_inflight_max_ = 0;
        stats_string_last_ = 0;
        stats_string_seen_ = false;
        // Advance from the previous boundary rather than from now, so a late tick
        // does not push every later report further and further out.
        next_report += report_every;
        if (next_report <= now) {
            next_report = now + report_every;
        }
    }

    // A last report, so both the file and the snapshot capture the end state.
    accumulate_stats_sample();
    const LogStats final_stats = sample_stats();
    publish_stats(final_stats);
    write_stats_row(final_stats);
}

inline void Logger::write_stats_header() {
    static constexpr std::string_view kHeader =
        "timestamp,interval_sec,sample_count,"
        "entries_produced,entries_consumed,produced_per_sec,consumed_per_sec,"
        "entry_queue_depth,entry_queue_depth_max,entry_queue_depth_mean,"
        "entry_queue_capacity,entry_queue_pct,entry_queue_pct_max,"
        "string_inflight_bytes,string_inflight_bytes_max,string_buffer_capacity,"
        "string_pct,string_pct_max,string_pct_valid,"
        "string_bytes_written,string_bytes_per_sec,string_turnover_pct,"
        "string_wraps_per_sec,entry_loss_count,string_loss_count,thread_ring_count\n";
    stats_stream_ << kHeader;
    stats_bytes_written_ = kHeader.size();
}

inline void Logger::open_stats_csv() {
    if (stats_file_.empty()) {
        return; // snapshots only; nothing to write
    }
    detail::open_buffered_stream(stats_stream_, stats_stream_buffer_, stats_file_,
                                 std::ios::out | std::ios::trunc,
                                 detail::kStreamBufferSize);
    if (!stats_stream_) {
        throw std::runtime_error("Failed to open statistics file: " + stats_file_.string());
    }
    write_stats_header();
}

inline void Logger::roll_stats_csv() {
    stats_stream_.flush();
    stats_stream_.close();

    std::filesystem::path backup = stats_file_;
    backup.replace_extension();
    backup += ".1.csv";

    std::error_code ec;
    std::filesystem::remove(backup, ec);
    std::filesystem::rename(stats_file_, backup, ec);
    if (ec) {
        // Same fallback the daily sink uses: a rename across devices fails, a
        // copy does not.
        std::filesystem::copy_file(stats_file_, backup,
                                   std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) {
            std::filesystem::remove(stats_file_, ec);
        }
    }

    detail::open_buffered_stream(stats_stream_, stats_stream_buffer_, stats_file_,
                                 std::ios::out | std::ios::trunc,
                                 detail::kStreamBufferSize);
    if (stats_stream_) {
        write_stats_header();
    }
}

inline void Logger::write_stats_row(const LogStats& stats) {
    if (stats_file_.empty() || !stats_stream_.is_open()) {
        return;
    }
    if (stats_max_file_size_ != 0 && stats_bytes_written_ >= stats_max_file_size_) {
        roll_stats_csv();
        if (!stats_stream_.is_open()) {
            return;
        }
    }

    std::string row;
    row.reserve(256);
    TimestampFormatter{TimestampFormatter::Format::WITH_MICROSECONDS}
        .append_timestamp(row, stats.timestamp_ns);
    // No field can contain a comma, so the rows need no quoting.
    std::format_to(std::back_inserter(row),
                   ",{:.6f},{},{},{},{:.3f},{:.3f},{},{},{:.2f},{},{:.2f},{:.2f},"
                   "{},{},{},{:.2f},{:.2f},{},{},{:.3f},{:.3f},{:.3f},{},{},{}\n",
                   stats.interval_sec, stats.sample_count,
                   stats.entries_produced, stats.entries_consumed,
                   stats.produced_per_sec, stats.consumed_per_sec,
                   stats.entry_queue_depth, stats.entry_queue_depth_max,
                   stats.entry_queue_depth_mean, stats.entry_queue_capacity,
                   stats.entry_queue_pct, stats.entry_queue_pct_max,
                   stats.string_inflight_bytes, stats.string_inflight_bytes_max,
                   stats.string_buffer_capacity,
                   stats.string_pct, stats.string_pct_max,
                   stats.string_pct_valid ? 1 : 0,
                   stats.string_bytes_written, stats.string_bytes_per_sec,
                   stats.string_turnover_pct, stats.string_wraps_per_sec,
                   stats.entry_loss_count, stats.string_loss_count, stats.thread_ring_count);

    stats_stream_ << row;
    stats_stream_.flush(); // a crash is exactly when these rows matter most
    stats_bytes_written_ += row.size();

    if (!stats_stream_ && !stats_write_failed_) {
        // Never throw here: this runs on a background thread, and a failed CSV must
        // not take the process down or stop stats_snapshot() from working. Say so
        // once rather than on every interval.
        stats_write_failed_ = true;
        std::fprintf(stderr, "SlickLogger: failed writing statistics to %s\n",
                     stats_file_.string().c_str());
    }
}

inline void Logger::set_source_location_options(bool enabled) noexcept {
    source_location_options_.store(enabled ? kSourceLocationEnabled : 0, std::memory_order_release);
}

inline void Logger::init(const std::filesystem::path& log_file, size_t log_queue_size, size_t string_buffer_size) {
    shutdown(); // make sure the logger is stopped
    add_sink(std::make_shared<FileSink>(log_file));
    
    // Ensure queue_size is power of 2
    create_local_queues(round_up_to_power_of_2(log_queue_size),
                        round_up_to_power_of_2(string_buffer_size), kDefaultStringItemsPerSlot);
    log_file_ = log_file;
    configure_thread_rings(LogConfig{});
    start();
}

inline void Logger::configure_thread_rings(const LogConfig& config) noexcept {
    const bool producer = config.mode == QueueMode::SharedProducer;
    thread_rings_ = config.thread_rings && (config.mode == QueueMode::Local || producer);
    const size_t ring_size = producer ? config.shared_thread_ring_size : config.thread_ring_size;
    thread_ring_size_ = std::clamp<size_t>(round_up_to_power_of_2(ring_size), 4096, size_t{1} << 30);
    max_thread_rings_ = producer ? std::clamp<uint32_t>(config.shared_thread_rings, 1, detail::shm_ring_segment::kMaxRings)
                                 : std::clamp<uint32_t>(config.max_thread_rings, 1, 4096);
    ring_poll_interval_ns_ = int64_t{config.writer_poll_interval_us} * 1000;
    ring_full_drops_ = config.thread_ring_full == RingFullPolicy::Drop;
}

inline std::string Logger::create_thread_rings() {
    ring_slots_ = std::make_unique<detail::thread_ring_slot[]>(max_thread_rings_);
    ring_slots_used_.store(0, std::memory_order_relaxed);
    thread_ring_max_payload_ = static_cast<uint32_t>(std::min<size_t>(thread_ring_size_ / 2, UINT32_MAX)) -
                               detail::producer_ring::kRecordHeader;
    if (mode_ != QueueMode::SharedProducer) {
        ring_views_ = std::make_unique<detail::ring_view[]>(max_thread_rings_);
        ring_fence_ = !detail::writer_barrier_available();
        local_rings_ = true;
        return {};
    }
    // A producer process: its rings are in its own segment, and it has no writer to wake.
    std::string why;
    if (!claim_registry_slot(why)) {
        ring_slots_.reset();
        thread_rings_ = false;
        return why;
    }
    auto* const segment = static_cast<detail::shm_ring_segment*>(ring_shm_.data());
    for (uint32_t i = 0; i < max_thread_rings_; ++i) {
        ring_slots_[i].ring.store(segment->ring(i), std::memory_order_relaxed);
    }
    ring_fence_ = false;
    ring_in_shm_ = true;
    spill_route_base_ = ((registry_generation_ & detail::kRouteGenerationMask)
                         << (detail::kRouteSlotBits + detail::kRouteRingBits)) | registry_slot_;
    spill_route_shift_ = detail::kRouteSlotBits;
    spill_progress_ = &registry_->read_index;
    string_epoch_ = &registry_->string_epoch;
    return {};
}

inline void Logger::start() {
    // Every init() builds fresh queues and then comes here, so the writer's view
    // of the entry ring starts over here too. 64 pages per ring for
    // entry_page_cursor_, or a page per slot in rings smaller than that: more pages
    // drop fewer entries early, fewer mean producers raise the cursor less often.
    torn_entry_count_.store(0, std::memory_order_relaxed);
    entry_page_cursor_.page.store(0, std::memory_order_relaxed);
    const uint32_t ring_shift = static_cast<uint32_t>(std::countr_zero(log_queue_->size()));
    entry_page_shift_ = ring_shift > 6 ? ring_shift - 6 : 0;

    // Before running_ and before any thread: open_stats_csv() throws on a file it
    // cannot create, and a throw from here must leave the logger untouched rather
    // than half-started with a live writer thread the failed caller never expects.
    if (stats_enabled_) {
        stats_depth_max_ = 0;
        stats_depth_sum_ = 0;
        stats_sample_count_ = 0;
        stats_string_inflight_max_ = 0;
        stats_string_last_ = 0;
        stats_string_seen_ = false;
        stats_bytes_written_ = 0;
        stats_has_previous_ = false;
        stats_write_failed_ = false;
        // Seeded with the ring cursor as it stands now, not with a "nothing known
        // yet" sentinel. Nothing this run reserves can end at or below it, so it
        // is a true floor, and until the first promotion it is also the exact
        // answer: the writer has confirmed no drain, so everything reserved since
        // start is still in flight. A fresh local ring starts at zero; a shared
        // segment starts wherever it was attached, which is why this is read
        // rather than assumed.
        stats_gen_entry_ = 0;
        stats_gen_string_ = 0;
        stats_gen_open_ = false;
        stats_gen_rings_.clear();
        stats_seen_epoch_ = UINT64_MAX;
        uint64_t string_floor =
            string_queue_ ? string_queue_->initial_reading_index() : 0;
        if (mode_ == QueueMode::SharedCollector && collect_backlog_) {
            // A collector replaying a backlog is the one case where the attach
            // point is not a floor. It rewinds its entry reader below that point
            // (see below), so the entries it is about to drain own strings that
            // producers reserved before it attached. The attach cursor would
            // declare those strings free from the first sample and report an
            // idle ring throughout the replay. Rewind the floor the same way the
            // reader is rewound, to the oldest position the ring can still hold:
            // anything older has been overwritten anyway, and what is left is in
            // flight until the replay has drained it.
            const uint64_t capacity = string_queue_ ? string_queue_->size() : 0;
            string_floor = string_floor > capacity ? string_floor - capacity : 0;
        }
        stats_string_frontier_.store(string_floor, std::memory_order_relaxed);
        open_stats_csv();
    }

    shared_head_ready_ = false;
    shared_gate_ring_ = nullptr;
    shared_gate_view_ = nullptr;
    std::string ring_warning;
    if (thread_rings_) {
        ring_warning = create_thread_rings();
    }
    running_ = true;

    // A shared-memory producer has no sinks and no writer thread: the collector
    // process owns both and drains the shared queue on everyone's behalf.
    if (mode_ != QueueMode::SharedProducer) {
        // Initialize read_index_ before starting the thread
        read_index_.store(log_queue_->initial_reading_index(), std::memory_order_relaxed);
        if (mode_ == QueueMode::SharedCollector && collect_backlog_) {
            // Producers may already have published into this segment before the
            // collector attached. Rewind to the oldest slot the ring can still
            // hold so nothing buffered is dropped; anything older than that has
            // been overwritten already.
            const uint64_t capacity = log_queue_->size();
            const uint64_t attached_at = read_index_.load(std::memory_order_relaxed);
            read_index_.store(attached_at > capacity ? attached_at - capacity : 0,
                              std::memory_order_relaxed);
        }
        shared_cursor_ = read_index_.load(std::memory_order_relaxed);
        if (registry_) {
            publish_shared_cursor();
            // Producers already running: their rings are backlog too.
            scan_registry(true);
        }

        // No wait for the thread to come up: running_ is already true, and the
        // queue is lock-free, so entries logged before the thread is scheduled
        // simply wait in the ring for it to drain them. A sleep here would not
        // be a handshake anyway, and on Windows it would add ~15.6ms to every
        // init().
        writer_thread_ = std::thread([this]() { writer_thread_func(); });
    }
    // init() is no hot path, and the thread calling it often logs the most: its
    // ring is faulted in here rather than one page at a time on later calls.
    prepare_thread();
    log(LogLevel::L_INFO, "SlickLogger v{}", SLICK_LOGGER_VERSION);
    if (!ring_warning.empty()) {
        log(LogLevel::L_WARN, "SlickLogger: no thread rings in shared memory ({}), logging through the shared rings",
            ring_warning);
    }

    // Spawned last, so the banner above is already in the queue rather than
    // racing the first sample. The CSV is already open by this point.
    if (stats_enabled_) {
        stats_thread_ = std::thread([this]() { stats_thread_func(); });
    }
}

inline void Logger::init(const LogConfig& config) {
    shutdown(); // make sure the logger is stopped

    if (config.mode == QueueMode::SharedProducer) {
        // The collector process owns the sinks; a producer that also held sinks
        // would write the same entry twice and defeat the point of centralizing.
        if (!config.sinks.empty()) {
            throw std::runtime_error(
                "SharedProducer mode must not define sinks. The collector process owns the sinks.");
        }
    }
    else if (config.sinks.empty()) {
        throw std::runtime_error("No sink. Sinks should be added in the config.");
    }

    // Before the sinks are registered, so add_sink() hands each one the default.
    // An empty config.pattern leaves any earlier set_pattern() alone rather than
    // silently clearing it.
    if (!config.pattern.empty()) {
        set_pattern(config.pattern);
    }
    // Before start(), so even its version banner carries the configured time.
    // Null leaves an earlier set_timestamper() alone, as with the pattern above.
    if (config.timestamper) {
        set_timestamper(config.timestamper);
    }

    for (auto& sink : config.sinks) {
        add_sink(sink);
    }

    set_level(config.min_level);
    set_source_location_options(config.include_source_location);

    // Written before start() spawns the statistics thread, which is the only
    // reader of these afterwards, so they need no synchronization.
    stats_enabled_ = config.enable_stats;
    stats_file_ = config.stats_file;
    stats_interval_ms_ = std::max(1u, config.stats_interval_ms);
    // Oversampling faster than the reporting interval is the point; slower than it
    // would starve the reports, so clamp rather than honour it.
    stats_sample_interval_ms_ =
        std::clamp(config.stats_sample_interval_ms, 1u, stats_interval_ms_);
    stats_max_file_size_ = config.stats_max_file_size;

    // Ensure queue_size is power of 2
    size_t log_queue_size = round_up_to_power_of_2(config.log_queue_size);
    size_t string_buffer_size = round_up_to_power_of_2(config.string_buffer_size);

    if (config.mode == QueueMode::Local) {
        create_local_queues(log_queue_size, string_buffer_size, config.string_items_per_slot);
    }
    else {
        setup_shared_queues(config, static_cast<uint32_t>(log_queue_size),
                            static_cast<uint32_t>(string_buffer_size),
                            normalize_items_per_slot(config.string_items_per_slot, string_buffer_size));
    }
    configure_thread_rings(config);
    if (mode_ != QueueMode::Local) {
        try {
            setup_registry(config);
        } catch (...) {
            close_registry();
            log_queue_.reset();
            string_queue_.reset();
            mode_ = QueueMode::Local;
            shm_name_.clear();
            entry_flags_ = 0;
            pid_ = 0;
            thread_rings_ = false;
            throw;
        }
    }
    start();
}

inline void Logger::validate_shared_memory_name(const std::string& name) {
    // The string ring lives in a companion segment named "<name>_str", and macOS
    // caps shm_open names at 31 characters, so the base name has to leave room.
    constexpr size_t kMaxNameLength = 24;

    if (name.empty()) {
        throw std::runtime_error("shared_memory_name is required when mode is not QueueMode::Local.");
    }
    if (name.size() > kMaxNameLength) {
        throw std::runtime_error("shared_memory_name '" + name + "' is longer than "
                                 + std::to_string(kMaxNameLength) + " characters.");
    }
    for (char c : name) {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                          || (c >= '0' && c <= '9') || c == '_';
        if (!allowed) {
            throw std::runtime_error("shared_memory_name '" + name +
                                     "' may only contain characters in [A-Za-z0-9_].");
        }
    }
}

inline size_t Logger::truncated_tag_length(std::string_view tag) noexcept {
    constexpr size_t kMaxTagBytes = SLICK_LOGGER_TAG_SIZE - 1; // leave room for the NUL
    if (tag.size() <= kMaxTagBytes) {
        return tag.size(); // fits whole, nothing to cut
    }
    // Never cut in the middle of a UTF-8 sequence: walk back from the cut point
    // over continuation bytes (0b10xxxxxx) so the stored tag stays printable.
    // tag[length] is in range here because tag.size() > kMaxTagBytes.
    size_t length = kMaxTagBytes;
    while (length > 0 && (static_cast<unsigned char>(tag[length]) & 0xC0) == 0x80) {
        --length;
    }
    return length;
}

template<typename T>
inline std::unique_ptr<slick::queue<T, Logger::logger_queue_traits>> Logger::open_shared_queue(const std::string& name, uint32_t size,
                                                                                         uint32_t items_per_slot) {
    std::string attach_error;
    try {
        // Attach to a segment somebody else already created. Sizing then comes
        // from its header, so a producer automatically matches the collector.
        return std::make_unique<slick::queue<T, logger_queue_traits>>(name.c_str());
    }
    catch (const std::exception& e) {
        // Usually just "nothing there yet". Keep the reason: if creating fails too,
        // reporting only the second error hides why the attach did not work, which
        // matters when the real cause was a creator still initializing rather than
        // a missing segment.
        attach_error = e.what();
    }

    try {
        // Create it. Still create-or-attach, so a process that loses the race to
        // another creator simply attaches instead, and throws if that creator
        // chose a different items_per_slot.
        return std::make_unique<slick::queue<T, logger_queue_traits>>(size, items_per_slot, name.c_str());
    }
    catch (const std::exception& e) {
        throw std::runtime_error(std::string(e.what())
                                 + " (attaching to the existing segment first failed with: "
                                 + attach_error + ")");
    }
}

inline void Logger::setup_shared_queues(const LogConfig& config, uint32_t queue_size, uint32_t string_buffer_size,
                                        uint32_t string_items_per_slot) {
    validate_shared_memory_name(config.shared_memory_name);

    shm_name_ = config.shared_memory_name;
    mode_ = config.mode;
    collect_backlog_ = config.collect_backlog;
    stalled_entry_timeout_ms_ = config.stalled_entry_timeout_ms;

    try {
        log_queue_ = open_shared_queue<LogEntry>(shm_name_, queue_size);
        string_queue_ = open_shared_queue<char>(shm_name_ + "_str", string_buffer_size, string_items_per_slot);
    }
    catch (const std::exception& e) {
        log_queue_.reset();
        string_queue_.reset();
        mode_ = QueueMode::Local;
        shm_name_.clear();
        // A size or element-size mismatch means another process attached to the
        // same name with different settings or a different build of the header.
        throw std::runtime_error("Failed to attach shared log queue '" + config.shared_memory_name
                                 + "': " + e.what()
                                 + ". All processes must agree on slick-logger version, "
                                   "SLICK_LOGGER_MAX_ARGS, log_queue_size, string_buffer_size and "
                                   "string_items_per_slot.");
    }

    // String references become ring indices so the collector can resolve them
    // against its own mapping of the segment.
    entry_flags_ = kEntryOffsets;
#ifdef _WIN32
    pid_ = static_cast<uint32_t>(::_getpid());
#else
    pid_ = static_cast<uint32_t>(::getpid());
#endif
    std::memset(tag_, 0, sizeof(tag_));
    std::memcpy(tag_, config.process_tag.data(), truncated_tag_length(config.process_tag));
}

inline std::string Logger::producer_segment_name(uint32_t slot) const {
    // '.' is not allowed in shared_memory_name, so no other name can collide.
    return shm_name_ + ".r" + std::to_string(slot);
}

inline void Logger::setup_registry(const LogConfig& config) {
    using registry_t = detail::shm_registry;
    const bool collector = mode_ == QueueMode::SharedCollector;
    if (!collector && !thread_rings_) {
        return; // a producer on the shared rings never needs it
    }
    // The creator writes the header, then sets ready. Opening can race it, so
    // keep trying for a while rather than read a half-built header.
    const std::string name = shm_name_ + ".reg";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    for (;;) {
        slick::shm::shared_memory shm(name.c_str(), sizeof(registry_t), slick::shm::open_or_create);
        auto* const registry = static_cast<registry_t*>(shm.data());
        if (registry && shm.is_creator()) {
            registry->magic = registry_t::kMagic;
            registry->layout_version = registry_t::kLayoutVersion;
            registry->slot_count = registry_t::kSlotCount;
            registry->ready.store(1, std::memory_order_release);
        }
        if (registry && shm.size() >= sizeof(registry_t) && registry->ready.load(std::memory_order_acquire) == 1) {
            if (registry->magic != registry_t::kMagic || registry->layout_version != registry_t::kLayoutVersion ||
                registry->slot_count != registry_t::kSlotCount) {
                throw std::runtime_error("shared memory registry '" + name + "' has layout version " +
                                         std::to_string(registry->layout_version) + ", this build uses " +
                                         std::to_string(registry_t::kLayoutVersion) +
                                         ". All processes must run the same slick-logger version.");
            }
            registry_shm_ = std::move(shm);
            registry_ = registry;
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            throw std::runtime_error("shared memory registry '" + name +
                                     "' is not initialized: a stale or foreign segment, remove it");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!collector) {
        return;
    }
    // One collector at a time: two would both hand ring space back to producers.
    const uint64_t lease = detail::collector_lease(detail::current_process_id());
    uint64_t holder = registry_->collector.load(std::memory_order_acquire);
    for (;;) {
        if (holder != 0 && holder != lease && detail::collector_lease_running(holder)) {
            throw std::runtime_error("another collector (pid " + std::to_string(holder >> 32) +
                                     ") is attached to '" + shm_name_ + "'");
        }
        if (registry_->collector.compare_exchange_weak(holder, lease, std::memory_order_acq_rel,
                                                       std::memory_order_acquire)) {
            break;
        }
    }
    collector_lease_ = lease;
    string_epoch_ = &registry_->string_epoch;
    registry_backlog_ = config.collect_backlog;
    remote_ = std::make_unique<detail::remote_producer[]>(registry_t::kSlotCount);
    remote_views_.clear();
    registry_changes_seen_ = registry_->changes.load(std::memory_order_acquire);
    next_registry_scan_ns_ = 0;
    remote_flush_targets_.clear();
    remote_flush_generation_ = 0;
}

inline bool Logger::claim_registry_slot(std::string& why) noexcept {
    using slot_t = detail::shm_registry_slot;
    try {
        const uint32_t pid = detail::current_process_id();
        const uint64_t start_time = detail::process_start_time(pid);
        const size_t bytes = detail::shm_ring_segment::bytes(max_thread_rings_, thread_ring_size_);
        // A free slot first. Failing that, one whose owner closed or died and whose
        // segment went with it, so nothing in it can still be read.
        for (int pass = 0; pass < 2; ++pass) {
            for (uint32_t i = 0; i < detail::shm_registry::kSlotCount; ++i) {
                slot_t& slot = registry_->slots[i];
                uint64_t control = slot.control.load(std::memory_order_acquire);
                const uint32_t state = slot_t::state_of(control);
                const std::string name = producer_segment_name(i);
                if (pass == 0 ? state != slot_t::kFree
                              : !(state == slot_t::kClosing ||
                                  (state == slot_t::kActive &&
                                   !detail::process_running(slot.pid.load(std::memory_order_relaxed),
                                                            slot.start_time.load(std::memory_order_relaxed)))) ||
                                    slick::shm::shared_memory::exists(name.c_str())) {
                    continue;
                }
                // A new generation on claiming, so a claim taken over never passes for the new one.
                const uint32_t generation = slot_t::generation_of(control) + 1;
                const uint64_t claiming = slot_t::make(slot_t::kClaiming, generation);
                if (!slot.control.compare_exchange_strong(control, claiming, std::memory_order_acq_rel,
                                                          std::memory_order_relaxed)) {
                    continue;
                }
                slot.pid.store(pid, std::memory_order_relaxed);
                slot.start_time.store(start_time, std::memory_order_relaxed);
                try {
                    slick::shm::shared_memory::remove(name.c_str()); // a stale segment: the slot is ours now
                    slick::shm::shared_memory segment(name.c_str(), bytes, slick::shm::create_only);
                    auto* const header = static_cast<detail::shm_ring_segment*>(segment.data());
                    header->magic = detail::shm_ring_segment::kMagic;
                    header->layout_version = detail::shm_ring_segment::kLayoutVersion;
                    header->ring_layout_version = detail::producer_ring::kLayoutVersion;
                    header->generation = generation;
                    header->ring_count = max_thread_rings_;
                    header->ring_capacity = thread_ring_size_;
                    header->producer_base = reinterpret_cast<uintptr_t>(header);
                    header->record_layout = detail::shm_ring_segment::record_layout_of();
                    for (uint32_t r = 0; r < max_thread_rings_; ++r) {
                        detail::producer_ring::create(header->ring(r), thread_ring_size_);
                    }
                    uint64_t expected = claiming;
                    if (!slot.control.compare_exchange_strong(expected, slot_t::make(slot_t::kActive, generation),
                                                              std::memory_order_acq_rel, std::memory_order_relaxed)) {
                        continue; // freed under us as a dead claim: leave it to its next owner
                    }
                    registry_->changes.fetch_add(1, std::memory_order_release);
                    ring_shm_ = std::move(segment);
                    registry_slot_ = i;
                    registry_generation_ = generation;
                    return true;
                } catch (const std::exception& e) {
                    why = e.what();
                    uint64_t expected = claiming;
                    slot.control.compare_exchange_strong(expected, slot_t::make(slot_t::kFree, generation),
                                                         std::memory_order_release, std::memory_order_relaxed);
                }
            }
        }
        if (why.empty()) {
            why = "all " + std::to_string(detail::shm_registry::kSlotCount) + " registry slots are taken";
        }
    } catch (const std::exception& e) {
        why = e.what();
    }
    return false;
}

inline void Logger::close_registry() noexcept {
    using slot_t = detail::shm_registry_slot;
    if (!registry_) {
        return;
    }
    if (remote_) {
        // Collector: a closing producer drained by now is freed; the rest stay
        // registered for the next collector.
        for (uint32_t i = 0; i < detail::shm_registry::kSlotCount; ++i) {
            detail::remote_producer& producer = remote_[i];
            if (producer.views) {
                detach_producer(i, producer.closing && producer.owns_slot && producer_drained(producer));
            }
        }
        uint64_t lease = collector_lease_;
        if (lease != 0) {
            registry_->collector.compare_exchange_strong(lease, 0, std::memory_order_release, std::memory_order_relaxed);
        }
        remote_.reset();
        remote_views_.clear();
        remote_views_.shrink_to_fit(); // free it with remote_, so a reopened collector starts with no allocation
        remote_flush_targets_.clear();
        collector_lease_ = 0;
        remote_retired_produced_ = remote_retired_consumed_ = remote_retired_dropped_ = 0;
        remote_produced_.store(0, std::memory_order_relaxed);
        remote_consumed_.store(0, std::memory_order_relaxed);
        remote_dropped_.store(0, std::memory_order_relaxed);
        remote_rings_.store(0, std::memory_order_relaxed);
    }
    if (registry_slot_ != kNoSlot) {
        // Producer: unmapped first, so by the time the collector frees the slot no
        // handle of this process keeps the segment's name taken.
        ring_shm_ = slick::shm::shared_memory{};
        uint64_t expected = slot_t::make(slot_t::kActive, registry_generation_);
        registry_->slots[registry_slot_].control.compare_exchange_strong(
            expected, slot_t::make(slot_t::kClosing, registry_generation_), std::memory_order_acq_rel,
            std::memory_order_relaxed);
        registry_->changes.fetch_add(1, std::memory_order_release);
        registry_slot_ = kNoSlot;
        registry_generation_ = 0;
    }
    registry_shm_ = slick::shm::shared_memory{};
    registry_ = nullptr;
}

inline void Logger::poll_registry() {
    const uint64_t changes = registry_->changes.load(std::memory_order_acquire);
    const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (changes == registry_changes_seen_ && now_ns < next_registry_scan_ns_) {
        return;
    }
    registry_changes_seen_ = changes;
    next_registry_scan_ns_ = now_ns + kRegistryScanMs * 1000000;
    scan_registry(false);
}

inline void Logger::scan_registry(bool initial) {
    using slot_t = detail::shm_registry_slot;
    const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    for (uint32_t i = 0; i < detail::shm_registry::kSlotCount; ++i) {
        slot_t& slot = registry_->slots[i];
        detail::remote_producer& producer = remote_[i];
        const uint64_t control = slot.control.load(std::memory_order_acquire);
        const uint32_t state = slot_t::state_of(control);
        if (producer.views) {
            if (slot_t::generation_of(control) != producer.generation ||
                (state != slot_t::kActive && state != slot_t::kClosing)) {
                producer.closing = true; // the slot moved on: finish this one and leave the slot be
                producer.owns_slot = false;
            } else if (state == slot_t::kClosing || !detail::process_running(producer.pid, producer.start_time)) {
                producer.closing = true; // closed or died: what it published is all there is
            }
            if (producer.closing && producer_drained(producer)) {
                detach_producer(i, producer.owns_slot);
            }
            continue;
        }
        if (state == slot_t::kActive || state == slot_t::kClosing) {
            // On Retry the slot keeps its segment, records and all, for the next scan.
            if (attach_producer(i, initial && !registry_backlog_) == AttachResult::Unreadable &&
                (state == slot_t::kClosing || !detail::process_running(slot.pid.load(std::memory_order_relaxed),
                                                                       slot.start_time.load(std::memory_order_relaxed)))) {
                free_registry_slot(i, control); // nothing to read, and nobody left to write it
            }
        } else if (state == slot_t::kClaiming) {
            // A claimer records its pid just after it claims, so give it time.
            if (producer.claiming_control != control) {
                producer.claiming_control = control;
                producer.claiming_since_ns = now_ns;
            } else if (now_ns - producer.claiming_since_ns > 1000000000 &&
                       !detail::process_running(slot.pid.load(std::memory_order_relaxed),
                                                slot.start_time.load(std::memory_order_relaxed))) {
                free_registry_slot(i, control); // died building its segment
            }
        }
    }
    publish_remote_totals();
}

inline Logger::AttachResult Logger::attach_producer(uint32_t index, bool skip_backlog) {
    using slot_t = detail::shm_registry_slot;
    using segment_t = detail::shm_ring_segment;
    const slot_t& slot = registry_->slots[index];
    const uint64_t control = slot.control.load(std::memory_order_acquire);
    const uint32_t state = slot_t::state_of(control);
    if (state != slot_t::kActive && state != slot_t::kClosing) {
        return AttachResult::Unreadable;
    }
    const uint32_t generation = slot_t::generation_of(control);
    try {
        slick::shm::shared_memory segment(producer_segment_name(index).c_str(), slick::shm::open_existing);
        auto* const header = static_cast<segment_t*>(segment.data());
        if (!header || segment.size() < sizeof(segment_t) || header->magic != segment_t::kMagic ||
            header->generation != generation) {
            return AttachResult::Unreadable; // not the segment this generation built
        }
        if (header->layout_version != segment_t::kLayoutVersion ||
            header->ring_layout_version != detail::producer_ring::kLayoutVersion ||
            header->record_layout != segment_t::record_layout_of() || header->ring_count == 0 ||
            header->ring_count > segment_t::kMaxRings || !detail::producer_ring::valid_capacity(header->ring_capacity) ||
            segment.size() < segment_t::bytes(header->ring_count, header->ring_capacity)) {
            detail::remote_producer& producer = remote_[index];
            if (producer.refused_generation != generation) {
                producer.refused_generation = generation;
                log(LogLevel::L_WARN, "SlickLogger: producer pid {} was built with another slick-logger layout "
                                      "(version or SLICK_LOGGER_TAG_SIZE); its thread rings are not read",
                    slot.pid.load(std::memory_order_relaxed));
            }
            return AttachResult::Unreadable;
        }
        const uint32_t count = header->ring_count;
        auto views = std::make_unique<detail::ring_view[]>(count);
        const uintptr_t delta = reinterpret_cast<uintptr_t>(header) - static_cast<uintptr_t>(header->producer_base);
        for (uint32_t r = 0; r < count; ++r) {
            detail::producer_ring* const ring = header->ring(r);
            if (ring->layout_version() != detail::producer_ring::kLayoutVersion ||
                ring->capacity() != header->ring_capacity) {
                return AttachResult::Unreadable;
            }
            detail::ring_view& view = views[r];
            view.ring = ring;
            view.reader = detail::ring_reader(*ring);
            view.remote = true;
            view.delta = delta;
            if (skip_backlog) {
                view.reader.skip();
            }
        }
        // Reserve room for every ring before committing. A push_back that threw
        // partway would leave the producer attached with rings nobody reads or retries.
        remote_views_.reserve(remote_views_.size() + count);
        detail::remote_producer& producer = remote_[index];
        producer.segment = std::move(segment);
        producer.views = std::move(views);
        producer.ring_count = count;
        producer.generation = generation;
        producer.pid = slot.pid.load(std::memory_order_relaxed);
        producer.start_time = slot.start_time.load(std::memory_order_relaxed);
        producer.closing = state == slot_t::kClosing;
        producer.owns_slot = true;
        for (uint32_t r = 0; r < count; ++r) {
            remote_views_.push_back(&producer.views[r]);
        }
        publish_remote_totals(); // attached outside a scan too: flush(), the frontier, a spill
        return AttachResult::Attached;
    } catch (const std::bad_alloc&) {
        return AttachResult::Retry;
    } catch (const std::system_error& e) {
        // Opening the segment failed. Not found or permission denied is final. Anything
        // else, such as running out of handles or address space, is retried.
        const std::error_code& ec = e.code();
        return ec == slick::shm::errc::not_found || ec == std::errc::permission_denied ? AttachResult::Unreadable
                                                                                       : AttachResult::Retry;
    } catch (const std::exception&) {
        return AttachResult::Unreadable;
    }
}

inline void Logger::attach_new_producers() noexcept {
    using slot_t = detail::shm_registry_slot;
    for (uint32_t i = 0; i < detail::shm_registry::kSlotCount; ++i) {
        if (remote_[i].views) {
            continue;
        }
        const uint32_t state = slot_t::state_of(registry_->slots[i].control.load(std::memory_order_acquire));
        if (state == slot_t::kActive || state == slot_t::kClosing) {
            attach_producer(i, false); // a producer logs only once active, so nothing it logged is missed
        }
    }
}

inline void Logger::detach_producer(uint32_t index, bool free_slot) {
    using slot_t = detail::shm_registry_slot;
    detail::remote_producer& producer = remote_[index];
    const detail::ring_view* const first = producer.views.get();
    const detail::ring_view* const last = first + producer.ring_count;
    std::erase_if(remote_views_, [&](const detail::ring_view* view) {
        return std::less_equal<>{}(first, view) && std::less<>{}(view, last);
    });
    if (shared_gate_view_ && std::less_equal<>{}(first, shared_gate_view_) && std::less<>{}(shared_gate_view_, last)) {
        shared_gate_view_ = nullptr; // drained by now, so the spill waiting on it may go
        shared_gate_ring_ = nullptr;
    }
    // The statistics snapshot must not hold on to rings about to be unmapped.
    std::erase_if(stats_gen_rings_, [&](const auto& noted) {
        for (uint32_t r = 0; r < producer.ring_count; ++r) {
            if (noted.first == producer.views[r].ring) {
                return true;
            }
        }
        return false;
    });
    for (uint32_t r = 0; r < producer.ring_count; ++r) {
        const detail::producer_ring* const ring = producer.views[r].ring;
        remote_retired_produced_ += ring->records();
        remote_retired_consumed_ += ring->released_records();
        remote_retired_dropped_ += ring->drops();
    }
    const uint32_t generation = producer.generation;
    producer.views.reset();
    producer.segment = slick::shm::shared_memory{};
    producer.ring_count = 0;
    producer.closing = false;
    if (free_slot) {
        const uint64_t closing = slot_t::make(slot_t::kClosing, generation);
        const uint64_t active = slot_t::make(slot_t::kActive, generation);
        free_registry_slot(index, slot_t::state_of(registry_->slots[index].control.load(std::memory_order_acquire)) ==
                                          slot_t::kClosing ? closing : active);
    }
}

inline void Logger::free_registry_slot(uint32_t index, uint64_t control) noexcept {
    using slot_t = detail::shm_registry_slot;
    // Remove the segment before freeing the slot, or it could be a new owner's.
    // Its spills carry their own pid, so the slot can be freed right away.
    slick::shm::shared_memory::remove(producer_segment_name(index).c_str());
    registry_->slots[index].control.compare_exchange_strong(
        control, slot_t::make(slot_t::kFree, slot_t::generation_of(control)), std::memory_order_acq_rel,
        std::memory_order_relaxed);
}

inline bool Logger::producer_drained(const detail::remote_producer& producer) noexcept {
    for (uint32_t r = 0; r < producer.ring_count; ++r) {
        const detail::ring_view& view = producer.views[r];
        if (view.head || view.ring->written() != view.ring->released()) {
            return false;
        }
    }
    return true;
}

inline void Logger::publish_remote_totals() noexcept {
    uint64_t produced = remote_retired_produced_;
    uint64_t consumed = remote_retired_consumed_;
    uint64_t dropped = remote_retired_dropped_;
    for (const detail::ring_view* view : remote_views_) {
        consumed += view->ring->released_records(); // before records(), so depth never reads negative
        produced += view->ring->records();
        dropped += view->ring->drops();
    }
    remote_consumed_.store(consumed, std::memory_order_relaxed);
    remote_produced_.store(produced, std::memory_order_relaxed);
    remote_dropped_.store(dropped, std::memory_order_relaxed);
    remote_rings_.store(static_cast<uint32_t>(remote_views_.size()), std::memory_order_relaxed);
}

inline bool Logger::remote_flush_ready(uint64_t generation) {
    if (remote_flush_generation_ != generation) {
        // A new request: everything published by now has to be taken first,
        // including from producers that registered while the writer was busy.
        remote_flush_generation_ = generation;
        remote_flush_targets_.clear();
        attach_new_producers();
        for (uint32_t i = 0; i < detail::shm_registry::kSlotCount; ++i) {
            const detail::remote_producer& producer = remote_[i];
            for (uint32_t r = 0; producer.views && r < producer.ring_count; ++r) {
                const detail::producer_ring* const ring = producer.views[r].ring;
                const uint64_t written = ring->written();
                if (written != ring->released()) {
                    remote_flush_targets_.push_back({i, producer.generation, r, written});
                }
            }
        }
    }
    std::erase_if(remote_flush_targets_, [this](const flush_target& target) {
        const detail::remote_producer& producer = remote_[target.producer];
        return !producer.views || producer.generation != target.generation ||
               producer.views[target.ring].ring->released() >= target.written;
    });
    return remote_flush_targets_.empty();
}

inline bool Logger::collector_attached() const noexcept {
    const uint64_t lease = registry_ ? registry_->collector.load(std::memory_order_acquire) : 0;
    return lease != 0 && detail::collector_lease_running(lease);
}

inline void Logger::wait_for_collector(std::chrono::milliseconds limit) {
    if (!collector_attached()) {
        return; // a later collector replays what is still here
    }
    // What this process has logged so far: its rings, and its share of the shared
    // queue (threads past its rings, spills), which the collector's cursor covers.
    const uint64_t queue_target = log_queue_->initial_reading_index();
    std::vector<std::pair<const detail::producer_ring*, uint64_t>> targets;
    const uint32_t used = ring_slots_used_.load(std::memory_order_acquire);
    for (uint32_t i = 0; i < used; ++i) {
        const detail::producer_ring* const ring = ring_slots_[i].ring.load(std::memory_order_acquire);
        if (ring && ring->written() != ring->released()) {
            targets.emplace_back(ring, ring->written());
        }
    }
    const auto start = std::chrono::steady_clock::now();
    auto next_check = start + std::chrono::milliseconds(50);
    wait_until_ready([&] {
        bool done = registry_->read_index.load(std::memory_order_acquire) >= queue_target;
        for (const auto& [ring, target] : targets) {
            done = done && ring->released() >= target;
        }
        if (done) {
            return true;
        }
        const auto now = std::chrono::steady_clock::now();
        if (limit.count() > 0 && now - start >= limit) {
            return true;
        }
        if (now >= next_check) {
            next_check = now + std::chrono::milliseconds(50);
            return !collector_attached(); // it went away mid-wait
        }
        return false;
    });
}

inline void Logger::add_sink(std::shared_ptr<ISink> sink) {
    sink->set_index(static_cast<int>(sinks_.size()));
    // The single place every sink passes through, so applying the default here is
    // what lets set_pattern() be called before or after the add_*_sink() calls.
    // Unconditional even when there is no default, so the sink's record of what
    // it would inherit always matches this logger.
    sink->apply_default_pattern(pattern_store_, default_pattern_);
    sinks_.push_back(sink);
    if (!sink->name().empty()) {
        sinkname_index_map_[sink->name()] = sink->index();
    }
}

inline void Logger::set_pattern(std::string_view pattern) {
    // Compiled exactly once, here. An invalid pattern throws before any sink has
    // been touched, so a typo cannot leave half the sinks reformatted, and the
    // sinks that do take it then share the one formatter rather than each
    // compiling the same text over again. The loop itself cannot fail, since
    // apply_default_pattern() is noexcept, so the compile is the only step that
    // can, and it happens before the first sink is reached.
    const PatternFormatter* compiled = pattern_store_->get(pattern);
    default_pattern_ = compiled;
    for (auto& sink : sinks_) {
        if (sink) {
            sink->apply_default_pattern(pattern_store_, compiled);
        }
    }
}

inline void Logger::set_timestamper(std::shared_ptr<ITimestamper> timestamper) {
    if (timestamper == timestamper_) {
        return;
    }
    // Room first: push_back is the only step that can throw, and doing it before
    // the swap means a failure leaves the old timestamper fully in place.
    if (timestamper_) {
        retired_timestampers_.reserve(retired_timestampers_.size() + 1);
    }
    // Release so the new timestamper's own state is visible to every thread
    // that loads the pointer, see current_timestamp().
    active_timestamper_.store(timestamper.get(), std::memory_order_release);
    if (timestamper_) {
        retired_timestampers_.push_back(std::move(timestamper_));
    }
    timestamper_ = std::move(timestamper);
}

inline void Logger::release_sinks() {
    // Detach before dropping. A caller can still hold a shared_ptr to a sink this
    // logger is releasing, and an index left pointing at a slot that a later
    // add_sink() reuses would silently route that stale handle's entries to an
    // unrelated sink. -1 makes ISink::should_log() reject it instead.
    for (auto& sink : sinks_) {
        if (sink) {
            sink->set_index(-1);
        }
    }
    // sinkname_index_map_ holds string_view keys that point into the name strings
    // owned by each sink object, so it must be cleared before the sink shared_ptrs
    // are destroyed or dangling views would remain.
    sinkname_index_map_.clear();
    sinks_.clear();
}

inline void Logger::clear_sinks() {
    release_sinks();
}

template<typename SinkT>
inline std::shared_ptr<ISink> Logger::get_sink() const noexcept {
    for (auto &sink : sinks_) {
        if (dynamic_cast<SinkT*>(sink.get()) != nullptr) {
            return sink;
        }
    }
    return nullptr;
}

inline std::shared_ptr<ISink> Logger::get_sink(std::string_view name) const noexcept {
    auto iter = sinkname_index_map_.find(name);
    if (iter != sinkname_index_map_.end()) {
        int index = iter->second;
        if (index >= 0 && static_cast<size_t>(index) < sinks_.size()) [[likely]] {
            return sinks_[index];
        }
    }
    return nullptr;  
}

inline void Logger::init(size_t queue_size, size_t string_buffer_size) {
    shutdown(false); // make sure the logger is stopped

    if (sinks_.empty()) {
        throw std::runtime_error("No sink. Sinks should be added first before calling this.");
    }

    // Initialize the logger with sinks that were already added; add them before calling this
    // Ensure queue_size is power of 2
    create_local_queues(round_up_to_power_of_2(queue_size),
                        round_up_to_power_of_2(string_buffer_size), kDefaultStringItemsPerSlot);
    configure_thread_rings(LogConfig{});
    start();
}

inline void Logger::add_console_sink(bool use_colors, bool use_stderr_for_errors, std::string&& name) {
    add_sink(std::make_shared<ConsoleSink>(use_colors, use_stderr_for_errors, TimestampFormatter::Format::WITH_MICROSECONDS, std::move(name)));
}

inline void Logger::add_console_sink(TimestampFormatter::Format timestamp_format, bool use_colors, bool use_stderr_for_errors, std::string&& name) {
    add_sink(std::make_shared<ConsoleSink>(use_colors, use_stderr_for_errors, timestamp_format, std::move(name)));
}

inline void Logger::add_console_sink(const std::string& custom_timestamp_format, bool use_colors, bool use_stderr_for_errors, std::string&& name) {
    add_sink(std::make_shared<ConsoleSink>(custom_timestamp_format, use_colors, use_stderr_for_errors, std::move(name)));
}

inline void Logger::add_file_sink(const std::filesystem::path& path, std::string&& name) {
    add_sink(std::make_shared<FileSink>(path, TimestampFormatter::Format::WITH_MICROSECONDS, std::move(name)));
}

inline void Logger::add_file_sink(const std::filesystem::path& path, TimestampFormatter::Format timestamp_format, std::string&& name) {
    add_sink(std::make_shared<FileSink>(path, timestamp_format, std::move(name)));
}

inline void Logger::add_file_sink(const std::filesystem::path& path, const std::string& custom_timestamp_format, std::string&& name) {
    add_sink(std::make_shared<FileSink>(path, custom_timestamp_format, std::move(name)));
}

inline void Logger::add_rotating_file_sink(const std::filesystem::path& path, const RotationConfig& config, std::string&& name) {
    add_sink(std::make_shared<RotatingFileSink>(path, config, std::move(name)));
}

inline void Logger::add_rotating_file_sink(const std::filesystem::path& path, const RotationConfig& config, TimestampFormatter::Format timestamp_format, std::string&& name) {
    add_sink(std::make_shared<RotatingFileSink>(path, config, timestamp_format, std::move(name)));
}

inline void Logger::add_rotating_file_sink(const std::filesystem::path& path, const RotationConfig& config, const std::string& custom_timestamp_format, std::string&& name) {
    add_sink(std::make_shared<RotatingFileSink>(path, config, custom_timestamp_format, std::move(name)));
}

inline void Logger::add_daily_file_sink(const std::filesystem::path& path, const RotationConfig& config, std::string&& name) {
    add_sink(std::make_shared<DailyFileSink>(path, config, std::move(name)));
}

inline void Logger::add_daily_file_sink(const std::filesystem::path& path, const RotationConfig& config, TimestampFormatter::Format timestamp_format, std::string&& name) {
    add_sink(std::make_shared<DailyFileSink>(path, config, timestamp_format, std::move(name)));
}

inline void Logger::add_daily_file_sink(const std::filesystem::path& path, const RotationConfig& config, const std::string& custom_timestamp_format, std::string&& name) {
    add_sink(std::make_shared<DailyFileSink>(path, config, custom_timestamp_format, std::move(name)));
}

template<typename SinkT, typename... CtorArgs>
inline std::shared_ptr<SinkT> Logger::emplace_sink(CtorArgs&&... args) {
    auto sink = std::make_shared<SinkT>(std::forward<CtorArgs>(args)...);
    add_sink(sink);
    return sink;
}

inline std::shared_ptr<BinarySink> Logger::add_binary_sink(const std::filesystem::path& path, std::string&& name) {
    return emplace_sink<BinarySink>(path, std::move(name));
}

inline std::shared_ptr<EncodedFileSink> Logger::add_encoded_file_sink(const std::filesystem::path& path,
                                                                      std::string&& name) {
    return emplace_sink<EncodedFileSink>(path, std::move(name));
}

inline std::shared_ptr<RotatingEncodedFileSink> Logger::add_rotating_encoded_file_sink(
    const std::filesystem::path& path, const RotationConfig& config, std::string&& name) {
    return emplace_sink<RotatingEncodedFileSink>(path, config, std::move(name));
}

inline std::shared_ptr<DailyEncodedFileSink> Logger::add_daily_encoded_file_sink(
    const std::filesystem::path& path, const RotationConfig& config, std::string&& name) {
    return emplace_sink<DailyEncodedFileSink>(path, config, std::move(name));
}

template<typename FormatT, typename... Args>
inline void Logger::log(LogLevel level, FormatT&& format, Args&&... args) {
    log_to_sink_with_location(-1, level, nullptr, 0, false,
                              std::forward<FormatT>(format), std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void Logger::log_with_location(LogLevel level, const char* file_path, uint32_t line, FormatT&& format, Args&&... args) {
    const bool include_source_location = (source_location_options_.load(std::memory_order_relaxed) & kSourceLocationEnabled) != 0;
    const char* source_file = include_source_location ? detail::file_name_from_path(file_path) : nullptr;
    log_to_sink_with_location(-1, level,
                              source_file,
                              include_source_location ? line : 0,
                              true,
                              std::forward<FormatT>(format),
                              std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void Logger::log_with_static_location(LogLevel level, StaticSourceLocation location, uint32_t line,
                                             FormatT&& format, Args&&... args) {
    log_to_sink_with_static_location(-1, level, location, line,
                                     std::forward<FormatT>(format),
                                     std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void Logger::log_to_sink_with_static_location(int sink_index, LogLevel level, StaticSourceLocation location,
                                                     uint32_t line, FormatT&& format, Args&&... args) {
    const bool include_source_location = (source_location_options_.load(std::memory_order_relaxed) & kSourceLocationEnabled) != 0;
    log_at_location(sink_index, level,
                    include_source_location ? location.file_name : nullptr,
                    include_source_location ? location.file_length : 0,
                    include_source_location ? line : 0,
                    false,
                    std::forward<FormatT>(format),
                    std::forward<Args>(args)...);
}

#define IS_STRING_LITERAL(x) ([&]<class U = char>() { \
    return std::is_same_v<decltype(x), U const (&)[sizeof(x)]>; }()) 

template<typename FormatT, typename... Args>
inline void Logger::log_to_sink(int sink_index, LogLevel level, FormatT&& format, Args&&... args) {
    log_to_sink_with_location(sink_index, level, nullptr, 0, false,
                              std::forward<FormatT>(format), std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void Logger::log_to_sink_with_location(int sink_index, LogLevel level, const char* file_name, uint32_t line,
                                              bool copy_file_name,
                                              FormatT&& format, Args&&... args) {
    log_at_location(sink_index, level, file_name, 0, line, copy_file_name, std::forward<FormatT>(format),
                    std::forward<Args>(args)...);
}

template<typename FormatT, typename... Args>
inline void Logger::log_at_location(int sink_index, LogLevel level, const char* file_name, uint32_t file_length,
                                    uint32_t line, bool copy_file_name, FormatT&& format, Args&&... args) {
    if (!running_.load(std::memory_order_relaxed) || !log_queue_ || level < log_level_.load(std::memory_order_relaxed))
    {
        return;
    }

    const uint64_t timestamp = current_timestamp();

    // One test for Local mode's rings; a SharedProducer's are checked only past it.
    if (local_rings_) {
        if (log_to_thread_ring<false>(sink_index, level, file_name, file_length, line, copy_file_name, timestamp,
                                      format, args...)) {
            return;
        }
    } else if (ring_in_shm_) [[unlikely]] {
        // Packed into one tuple, scalars by value. Passed one by one, or by
        // reference, they add a few ns per call to the Local path above, even
        // when this branch is not taken.
        const std::tuple<FormatT&&, detail::cold_arg_t<Args>...> packed(
            std::forward<FormatT>(format), static_cast<detail::cold_arg_t<Args>>(args)...);
        if (log_to_shared_thread_ring(sink_index, level, file_name, file_length, line, copy_file_name, timestamp,
                                      packed)) {
            return;
        }
    }

    // In shared-memory mode every string reference must be a ring index, because
    // the segment maps at a different base address in each attached process.
    const bool use_offsets = (entry_flags_ & kEntryOffsets) != 0;

    // Everything bound for the string ring is copied there before the entry's
    // slot is reserved: the statistics frontier relies on a string never being
    // reserved after the slot that refers to it (see advance_string_frontier()).
    uint8_t flags = entry_flags_;
    StringRef file{};
    if (has_source_location(file_name, line)) {
        // A static file name lives in the caller's read-only data, which no other
        // process can address, so shared mode always copies it into the ring.
        // A length of 0 is unknown: measured here only when copying, else by the writer.
        file = (copy_file_name || use_offsets)
            ? store_string_in_queue(file_length ? std::string_view{file_name, file_length} : std::string_view{file_name})
            : StringRef{{file_name}, file_length};
        flags |= kEntryHasSourceLocation;
    } else {
        line = 0;
    }
    StringRef format_ref;
    if constexpr (IS_STRING_LITERAL(format)) {
        constexpr uint32_t format_length = static_cast<uint32_t>(sizeof(format) - 1);
        if (use_offsets) {
            format_ref = store_string_in_queue(std::string_view{format, format_length});
        } else {
            format_ref = StringRef{{format}, format_length};  // String literal: safe to store the pointer
            flags |= kEntryStaticFormat;
        }
    }
    else {
        // Non-literal format strings are copied into the string queue so their
        // lifetime extends until the writer thread consumes the entry.
        static_assert(std::is_convertible_v<FormatT, std::string_view>,
                      "Format string type must be a string literal or convertible to std::string_view.");
        format_ref = store_string_in_queue(
            std::string_view{std::forward<FormatT>(format)});
    }

    // Arguments are staged in an array sized for this call, so only the ones it
    // carries are ever written to the slot.
    constexpr size_t kMaxArgCount = is_single_format_args_v<Args...> ? SLICK_LOGGER_MAX_ARGS : sizeof...(Args);
    static_assert(kMaxArgCount <= SLICK_LOGGER_MAX_ARGS, "Too many log arguments");
    std::array<LogArgument, kMaxArgCount> staged_args;
    uint8_t arg_count = 0;
    if constexpr (is_single_format_args_v<Args...>) {
        // Pre-built std::format_args: unpack values on the calling thread
        // (format_args holds non-owning references).
        arg_count = enqueue_format_args(staged_args.data(),
            std::get<0>(std::forward_as_tuple(std::forward<Args>(args)...)));
    } else {
        arg_count = static_cast<uint8_t>(sizeof...(args));
        size_t arg_idx = 0;
        (enqueue_argument(staged_args[arg_idx++], std::forward<Args>(args)), ...);
    }
#if SLICK_LOGGER_ENABLE_THREAD_ID
    const uint32_t thread_id = detail::current_thread_id();
#else
    const uint32_t thread_id = 0;
#endif

    // The entry is written straight into its slot, field by field and only as
    // many arguments as it has, rather than built on the stack and copied whole:
    // a LogEntry is 327 bytes, most of them argument slots a call rarely fills.
    uint64_t index;
    LogEntry& entry = reserve_shared_entry(index, use_offsets);
    // A compile-time argument size on the usual path, so the copy is a few plain stores.
    write_entry(entry, format_ref, timestamp, file, thread_id, line, sink_index, level, flags, arg_count,
                staged_args.data(), (is_single_format_args_v<Args...> ? arg_count : kMaxArgCount) * sizeof(LogArgument));
    log_queue_->publish(index);
    wake_writer();
}

SLICK_LOGGER_FORCE_INLINE LogEntry& Logger::reserve_shared_entry(uint64_t& index, bool use_offsets) noexcept {
    index = log_queue_->reserve();
    if (!use_offsets) {
        // Announce the page before writing into it; see entry_page_cursor_.
        const uint64_t page = index >> entry_page_shift_;
        uint64_t announced = entry_page_cursor_.page.load(std::memory_order_relaxed);
        while (announced < page &&
               !entry_page_cursor_.page.compare_exchange_weak(announced, page, std::memory_order_relaxed)) {
        }
    }
    // Orders the reservation and the page above before every write to the slot
    // that follows, as seen by the writer thread's acquire fence in snapshot_entry():
    // a writer that copies any of those bytes also sees this slot's reuse announced,
    // and discards the copy.
    std::atomic_thread_fence(std::memory_order_release);
    return *(*log_queue_)[index];
}

SLICK_LOGGER_FORCE_INLINE void Logger::write_entry(LogEntry& entry, StringRef format, uint64_t timestamp,
                                                   StringRef file, uint32_t thread_id, uint32_t line,
                                                   int sink_index, LogLevel level, uint8_t flags, uint8_t arg_count,
                                                   const LogArgument* args, size_t arg_bytes) const noexcept {
    entry.format = format;
    entry.timestamp = timestamp;
    entry.file = file;
    entry.pid = pid_;
    entry.thread_id = thread_id;
    entry.line = line;
    entry.sink_index = sink_index;
    entry.level = level;
    entry.flags = flags;
    entry.arg_count = arg_count;
    std::memcpy(entry.tag, tag_, sizeof(entry.tag));
    if (arg_bytes != 0) {
        std::memcpy(entry.args, args, arg_bytes);
    }
}

template<typename Packed>
SLICK_LOGGER_NOINLINE bool Logger::log_to_shared_thread_ring(int sink_index, LogLevel level, const char* file_name,
                                                             uint32_t file_length, uint32_t line, bool copy_file_name,
                                                             uint64_t timestamp, const Packed& packed) {
    return std::apply(
        [&](auto&& format, auto&&... args) {
            return log_to_thread_ring<true>(sink_index, level, file_name, file_length, line, copy_file_name,
                                            timestamp, format, args...);
        },
        packed);
}

template<bool InShm, typename FormatT, typename... Args>
SLICK_LOGGER_FORCE_INLINE bool Logger::log_to_thread_ring(int sink_index, LogLevel level, const char* file_name,
                                                          uint32_t file_length, uint32_t line, bool copy_file_name,
                                                          uint64_t timestamp, FormatT&& format, Args&&... args) {
    detail::thread_ring_tls& tls = detail::tls_thread_ring;
    detail::producer_ring* ring = tls.ring;
    if (!thread_ring_current(tls)) [[unlikely]] {
        ring = attach_thread_ring(tls);
    }
    if (!ring) [[unlikely]] {
        return false; // no ring this run: the shared path, for every entry, so order holds
    }

    // Pass 1: every field as stored, strings still pointing at the caller's bytes.
    uint8_t flags = 0;
    size_t string_bytes = 0;
    StringRef file{};
    bool copy_file = false;
    if (has_source_location(file_name, line)) {
        if (copy_file_name) {
            string_bytes += stage_bytes(file, file_name, file_length ? file_length : std::strlen(file_name), true);
            copy_file = true;
        } else {
            file = StringRef{{file_name}, file_length}; // a length of 0 is unknown: the writer measures it
        }
        flags |= kEntryHasSourceLocation;
    } else {
        line = 0;
    }
    StringRef format_ref;
    if constexpr (IS_STRING_LITERAL(format)) {
        format_ref = StringRef{{format}, static_cast<uint32_t>(sizeof(format) - 1)};
        flags |= kEntryStaticFormat;
    } else {
        static_assert(std::is_convertible_v<FormatT, std::string_view>,
                      "Format string type must be a string literal or convertible to std::string_view.");
        const std::string_view text{format};
        string_bytes += stage_bytes(format_ref, text.data(), text.size(), true);
    }
    constexpr size_t kMaxArgCount = is_single_format_args_v<Args...> ? SLICK_LOGGER_MAX_ARGS : sizeof...(Args);
    static_assert(kMaxArgCount <= SLICK_LOGGER_MAX_ARGS, "Too many log arguments");
    // Converted by std::to_string into the shared string ring while staging, before
    // the record has a place: mark as far as it could end, and lower it once placed.
    constexpr bool kArgsUseStringRing = !is_single_format_args_v<Args...> && (detail::uses_string_ring_v<Args> || ...);
    if constexpr (kArgsUseStringRing) {
        mark_shared_strings(*ring, ring->written() + ring->capacity());
    }
    std::array<LogArgument, kMaxArgCount> staged_args;
    [[maybe_unused]] detail::rendered_format_args rendered; // staged views into it live until place_strings()
    uint8_t arg_count = 0;
    if constexpr (is_single_format_args_v<Args...>) {
        arg_count = unpack_format_args(staged_args.data(), std::get<0>(std::forward_as_tuple(args...)), rendered,
                                       [&](LogArgument& arg, auto&& value) {
                                           string_bytes += stage_argument(arg, std::forward<decltype(value)>(value));
                                       });
    } else {
        arg_count = static_cast<uint8_t>(sizeof...(args));
        size_t arg_idx = 0;
        ((string_bytes += stage_argument(staged_args[arg_idx++], args)), ...);
    }
    if constexpr (InShm) {
        string_bytes += stage_static_strings(file, copy_file, format_ref, flags);
    }

    // Copies every staged string to @p out, or to the shared string ring when null.
    const auto place_strings = [&](char* out) {
        if (string_bytes == 0) {
            return;
        }
        const auto place = [&](StringRef& ref, bool terminate) {
            if (out) [[likely]] {
                copy_staged(out, ref, terminate);
            } else if (ref.length != 0) {
                ref = store_bytes_in_queue(ref.ptr, ref.length, terminate);
            }
        };
        if (copy_file) {
            place(file, true);
        }
        if constexpr (InShm || !IS_STRING_LITERAL(format)) {
            place(format_ref, true); // in shared memory, a literal was staged too
        }
        if constexpr (is_single_format_args_v<Args...>) {
            for (uint8_t i = 0; i < arg_count; ++i) {
                LogArgument& arg = staged_args[i];
                if (arg.type == ArgType::STRING_DYNAMIC || arg.type == ArgType::BLOB) {
                    place(arg.value.dynamic_str, arg.type != ArgType::BLOB);
                }
            }
        } else if constexpr (kMaxArgCount > 0) {
            // Unrolled by the compiler: which arguments are strings is known here.
            constexpr bool kCopied[] = {detail::is_copied_string_v<Args>...};
            for (size_t i = 0; i < kMaxArgCount; ++i) {
                if (kCopied[i]) {
                    place(staged_args[i].value.dynamic_str, staged_args[i].type != ArgType::BLOB);
                }
            }
        }
    };

    // Pass 2: one reservation for the whole record, strings after the arguments.
    // Strings too big for the ring go to the shared string ring, and the record
    // stays here, so the thread's entries stay in order.
    const size_t arg_bytes = (is_single_format_args_v<Args...> ? arg_count : kMaxArgCount) * sizeof(LogArgument);
    size_t payload = offsetof(LogEntry, args) + arg_bytes + string_bytes;
    const bool inline_strings = payload <= thread_ring_max_payload_;
    if (!inline_strings) [[unlikely]] {
        payload -= string_bytes;
    }
    // Entries this thread spilled are still in the shared queue: its ring waits,
    // so a new record cannot overtake them. The writer's cursor moves with every
    // spilled entry it dispatches, so it is read only every kSpillCheckCalls.
    detail::thread_ring_slot& slot = *tls.slot;
    if (slot.spill_end != 0 && --slot.spill_check == 0) [[unlikely]] {
        slot.spill_check = kSpillCheckCalls;
        if (spill_progress_->load(std::memory_order_acquire) >= slot.spill_end) {
            slot.spill_end = 0;
        }
    }
    uint8_t* const record = slot.spill_end == 0 ? ring->try_reserve(static_cast<uint32_t>(payload)) : nullptr;
    if (!record) [[unlikely]] {
        if (ring_full_drops_) {
            ring->drop(); // counted in LogStats::entry_loss_count
            if constexpr (kArgsUseStringRing) {
                ring->mark_shared_strings(ring->written());
            }
            return true;
        }
        // Full, or an earlier spill is still pending: the shared queue instead of a
        // drop, flagged kEntrySpilled with the ring's route in pid. The writer
        // holds such an entry until the ring has been drained to where the spill
        // began, so the thread's order holds. Written here rather than in a helper,
        // so the arguments are still a compile-time size, as on the shared path.
        place_strings(nullptr); // to the shared string ring, before the slot as on the shared path
        if (slot.spill_end == 0) {
            begin_spill(slot, *ring);
        }
        uint64_t index;
        LogEntry& entry = reserve_shared_entry(index, InShm);
        write_entry(entry, format_ref, timestamp, file, tls.thread_id, line, sink_index, level,
                    static_cast<uint8_t>(flags | entry_flags_ | kEntrySpilled), arg_count, staged_args.data(),
                    arg_bytes);
        const uint32_t route =
            spill_route_base_ | (static_cast<uint32_t>(tls.slot - ring_slots_.get()) << spill_route_shift_);
        if constexpr (InShm) {
            entry.format.length |= route << 16; // see kEntrySpilled
            entry.file.length |= route & 0xFFFF0000u;
        } else {
            entry.pid = route;
        }
        log_queue_->publish(index);
        slot.spill_end = index + 1;
        if constexpr (kArgsUseStringRing) {
            ring->mark_shared_strings(ring->written());
        }
        wake_writer();
        return true;
    }
    if (!inline_strings) [[unlikely]] {
        mark_shared_strings(*ring, ring->reserved_end());
    }
    place_strings(inline_strings ? reinterpret_cast<char*>(record) + offsetof(LogEntry, args) + arg_bytes : nullptr);
    write_entry(*reinterpret_cast<LogEntry*>(record), format_ref, timestamp, file, tls.thread_id, line, sink_index,
                level, flags, arg_count, staged_args.data(), arg_bytes);
    ring->publish();
    if constexpr (kArgsUseStringRing) {
        ring->mark_shared_strings(ring->written()); // the record's own end, now it has one
    }
    if (ring_fence_) {
        std::atomic_thread_fence(std::memory_order_seq_cst); // see detail::writer_barrier_available()
    }
    wake_writer();
    return true;
}

SLICK_LOGGER_NOINLINE inline void Logger::mark_shared_strings(detail::producer_ring& ring, uint64_t end) noexcept {
    ring.mark_shared_strings(end);
    string_epoch_->fetch_add(1, std::memory_order_relaxed);
    // Before the string ring reservation that follows; pairs with the fence in
    // advance_string_frontier().
    std::atomic_thread_fence(std::memory_order_release);
}

SLICK_LOGGER_NOINLINE inline void Logger::begin_spill(detail::thread_ring_slot& slot,
                                                     detail::producer_ring& ring) noexcept {
    // Published before the entry that refers to it. A previous spill's entries
    // are all out by now, so nothing still waits on the old value.
    ring.set_spill_gate(ring.written());
    slot.spill_check = kSpillCheckCalls;
}

inline bool Logger::prepare_thread() noexcept {
    if (!running_.load(std::memory_order_relaxed) || !thread_rings_) {
        return false;
    }
    detail::thread_ring_tls& tls = detail::tls_thread_ring;
    if (!thread_ring_current(tls) && !attach_thread_ring(tls)) {
        return false;
    }
    if (!tls.ring) {
        return false; // every ring is taken
    }
    // A log call leaves the ring's pages to be faulted in as it fills. Fault them
    // all now instead, while the ring is still empty and so safe to overwrite.
    detail::thread_ring_slot& slot = *tls.slot;
    if (!slot.prefaulted && tls.ring->written() == tls.ring->released()) {
        tls.ring->prefault();
        slot.prefaulted = true;
    }
    return true;
}

SLICK_LOGGER_FORCE_INLINE bool Logger::thread_ring_current(const detail::thread_ring_tls& tls) const noexcept {
    // In this order: the slot may be read only once owner and generation match.
    return tls.owner == this && tls.generation == ring_generation_.load(std::memory_order_relaxed) &&
           (!tls.ring || tls.slot->ticket.load(std::memory_order_relaxed) == tls.ticket);
}

SLICK_LOGGER_NOINLINE inline detail::producer_ring* Logger::attach_thread_ring(detail::thread_ring_tls& tls) noexcept {
    const uint64_t generation = ring_generation_.load(std::memory_order_acquire);
#if SLICK_LOGGER_ENABLE_THREAD_ID
    const uint32_t thread_id = detail::current_thread_id();
#else
    const uint32_t thread_id = 0;
#endif
    // No ring when the registry is full: the thread then stays on the shared path
    // for the rest of the run, from every module, so its entries never split
    // across two sources.
    const uint32_t index = claim_thread_ring(generation);
    detail::thread_ring_slot* const slot = index == kNoSlot ? nullptr : &ring_slots_[index];
    detail::producer_ring* const ring = slot ? slot->ring.load(std::memory_order_relaxed) : nullptr;
    const uint64_t ticket = slot ? slot->ticket.load(std::memory_order_relaxed) : 0;
    tls = {this, generation, ring, slot, ticket, thread_id};
    return ring;
}

inline uint32_t Logger::claim_thread_ring(uint64_t generation) noexcept {
    using slot_t = detail::thread_ring_slot;
    slot_t* const slots = ring_slots_.get();
    const uint64_t me = detail::os_thread_id();
    // This thread may hold a slot already, claimed from another module: the host,
    // or a plugin logging through this Logger. Reusing it keeps the thread's
    // entries in one order. If that module unloaded, its exit hook orphaned the
    // slot while the thread lives on: take it back unless another thread got
    // there first.
    const uint32_t used = ring_slots_used_.load(std::memory_order_acquire);
    for (uint32_t i = 0; i < used; ++i) {
        if (slots[i].owner.load(std::memory_order_relaxed) != me) {
            continue;
        }
        uint32_t state = slots[i].state.load(std::memory_order_acquire);
        if (state == slot_t::kActive) {
            return i;
        }
        if (state == slot_t::kOrphaned &&
            slots[i].state.compare_exchange_strong(state, slot_t::kClaimed, std::memory_order_acquire,
                                                    std::memory_order_relaxed)) {
            return activate_slot(i, generation, false); // spills still pending stay ordered
        }
    }
    // Sent to the shared rings already, maybe from another module: a ring now would
    // put this thread's entries in two sources, where they can come out reordered.
    for (const detail::ring_fallback* node = ring_fallbacks_.load(std::memory_order_acquire); node;
         node = node->next) {
        if (node->owner == me) {
            return kNoSlot;
        }
    }
    for (uint32_t i = 0; i < max_thread_rings_; ++i) {
        uint32_t expected = slots[i].state.load(std::memory_order_acquire);
        if (expected == slot_t::kOrphaned) {
            // Its thread exited. Take it over once drained, rather than wait for a
            // parked writer to notice: positions carry on, so the writer needs no reset.
            const detail::producer_ring* old = slots[i].ring.load(std::memory_order_acquire);
            if (old->written() != old->released()) {
                continue;
            }
        } else if (expected != slot_t::kFree) {
            continue;
        }
        if (!slots[i].state.compare_exchange_strong(expected, slot_t::kClaimed, std::memory_order_acquire,
                                                    std::memory_order_relaxed)) {
            continue;
        }
        if (!slots[i].ring.load(std::memory_order_relaxed)) {
            try {
                // Not pre-faulted: a claim on a log call must stay cheap, and a ring
                // only costs what it is filled to. prepare_thread() faults it in.
                slots[i].ring.store(detail::producer_ring::allocate(thread_ring_size_, false).release(),
                                    std::memory_order_release);
            } catch (...) {
                slots[i].state.store(slot_t::kFree, std::memory_order_release);
                return fall_back(me);
            }
        }
        slots[i].owner.store(me, std::memory_order_relaxed);
        uint32_t seen = ring_slots_used_.load(std::memory_order_relaxed);
        while (seen <= i && !ring_slots_used_.compare_exchange_weak(seen, i + 1, std::memory_order_release,
                                                                    std::memory_order_relaxed)) {
        }
        return activate_slot(i, generation, true);
    }
    return fall_back(me);
}

inline uint32_t Logger::fall_back(uint64_t owner) noexcept {
    // Once per thread per run. A thread that later reuses the id inherits the
    // decision, which costs it speed, never order.
    if (auto* node = new (std::nothrow) detail::ring_fallback{owner, ring_fallbacks_.load(std::memory_order_relaxed)}) {
        while (!ring_fallbacks_.compare_exchange_weak(node->next, node, std::memory_order_release,
                                                      std::memory_order_relaxed)) {
        }
    }
    return kNoSlot;
}

inline uint32_t Logger::activate_slot(uint32_t index, uint64_t generation, bool new_owner) noexcept {
    detail::thread_ring_slot& slot = ring_slots_[index];
    if (new_owner) {
        slot.spill_end = 0; // a previous owner's spills need not be ordered against this thread's entries
    }
    // Set up by the claiming module only, so the slot is orphaned once. The hook
    // holds only the latest claim: a thread that logs through two Loggers keeps
    // the other slot until that Logger shuts down.
    detail::thread_ring_exit& exit_hook = detail::tls_thread_ring_exit;
    exit_hook.slot = &slot;
    exit_hook.generation_source = &ring_generation_;
    exit_hook.generation = generation;
    slot.ticket.fetch_add(1, std::memory_order_relaxed); // stale for every module that cached the old one
    slot.state.store(detail::thread_ring_slot::kActive, std::memory_order_release);
    return index;
}

template<typename T>
inline size_t Logger::stage_argument(LogArgument& arg, T&& value) {
    using DecayedT = std::decay_t<T>;
    using BareT = std::remove_reference_t<T>;
    if constexpr (!detail::is_copied_string_v<T>) {
        enqueue_argument(arg, std::forward<T>(value)); // scalars and pointers never touch the string ring
        return 0;
    } else if constexpr (std::is_same_v<DecayedT, BinaryView>) {
        arg.type = ArgType::BLOB;
        return stage_bytes(arg.value.dynamic_str, reinterpret_cast<const char*>(value.data), value.size, false);
    } else if constexpr (std::is_array_v<BareT>) {
        const char* data = const_cast<const char*>(static_cast<const volatile char*>(value));
        arg.type = ArgType::STRING_DYNAMIC;
        return stage_bytes(arg.value.dynamic_str, data, strnlen(data, std::extent_v<BareT>), true);
    } else if constexpr (std::is_pointer_v<DecayedT>) {
        arg.type = ArgType::STRING_DYNAMIC;
        return stage_bytes(arg.value.dynamic_str, value, std::strlen(value), true);
    } else {
        arg.type = ArgType::STRING_DYNAMIC; // std::string, std::string_view
        return stage_bytes(arg.value.dynamic_str, value.data(), value.size(), true);
    }
}

inline size_t Logger::stage_static_strings(StringRef& file, bool& copy_file, StringRef& format,
                                           uint8_t& flags) noexcept {
    // A static file name or literal format lives in this module's image, which
    // the collector process cannot read: copy them too.
    size_t bytes = 0;
    if ((flags & kEntryHasSourceLocation) && !copy_file) {
        bytes += stage_bytes(file, file.ptr, file.length ? file.length : std::strlen(file.ptr), true);
        copy_file = true;
    }
    if (flags & kEntryStaticFormat) {
        bytes += stage_bytes(format, format.ptr, format.length, true);
        flags = static_cast<uint8_t>(flags & ~kEntryStaticFormat);
    }
    return bytes;
}

inline size_t Logger::stage_bytes(StringRef& ref, const char* data, size_t size, bool terminate) noexcept {
    // Same rules as store_bytes_in_queue(): truncated, and empty points at a literal.
    const uint32_t length = static_cast<uint32_t>(std::min<size_t>(size, kMaxPayloadBytes));
    if (length == 0) {
        ref = StringRef{{""}, 0};
        return 0;
    }
    ref.ptr = data;
    ref.length = length;
    return length + (terminate ? 1 : 0);
}

inline void Logger::copy_staged(char*& out, StringRef& ref, bool terminate) noexcept {
    if (ref.length == 0) {
        return;
    }
    std::memcpy(out, ref.ptr, ref.length);
    ref.ptr = out;
    out += ref.length;
    if (terminate) {
        *out++ = '\0';
    }
}

template<typename T>
inline void Logger::enqueue_argument(LogArgument& arg, T&& value) {
    using DecayedT = std::decay_t<T>;
    using BareT = std::remove_reference_t<T>;

    if constexpr (std::is_same_v<DecayedT, bool>) {
        arg.type = ArgType::BOOL;
        arg.value.b = value;
    }
    else if constexpr (std::is_same_v<DecayedT, char>) {
        arg.type = ArgType::CHAR;
        arg.value.c = value;
    }
    else if constexpr (std::is_same_v<DecayedT, unsigned char>) {
        arg.type = ArgType::U_CHAR;
        arg.value.uc = value;
    }
    else if constexpr (std::is_same_v<DecayedT, wchar_t>) {
        arg.type = ArgType::WCHAR;
        arg.value.wc = value;
    }
    else if constexpr (std::is_integral_v<DecayedT>) {
        switch (sizeof(DecayedT)) {
        case sizeof(int8_t):
            if (std::is_signed_v<DecayedT>) {
                arg.type = ArgType::INT8_T;
                arg.value.i8 = static_cast<int8_t>(value);
            } else {
                arg.type = ArgType::UINT8_T;
                arg.value.u8 = static_cast<uint8_t>(value);
            }
            return;
        case sizeof(int16_t):
            if (std::is_signed_v<DecayedT>) {
                arg.type = ArgType::INT16_T;
                arg.value.i16 = static_cast<int16_t>(value);
            } else {
                arg.type = ArgType::UINT16_T;
                arg.value.u16 = static_cast<uint16_t>(value);
            }
            return;
        case sizeof(int32_t):
            if (std::is_signed_v<DecayedT>) {
                arg.type = ArgType::INT32_T;
                arg.value.i32 = static_cast<int32_t>(value);
            } else {
                arg.type = ArgType::UINT32_T;
                arg.value.u32 = static_cast<uint32_t>(value);
            }
            return;
        case sizeof(int64_t):
            if (std::is_signed_v<DecayedT>) {
                arg.type = ArgType::INT64_T;
                arg.value.i64 = static_cast<int64_t>(value);
            } else {
                arg.type = ArgType::UINT64_T;
                arg.value.u64 = static_cast<uint64_t>(value);
            }
            return;
        default:
            // larger integral types: convert to string
            arg.type = ArgType::STRING_DYNAMIC;
            arg.value.dynamic_str = store_string_in_queue(std::to_string(value));
            return;
        }
    }
    else if constexpr (std::is_floating_point_v<DecayedT>) {
        // Every floating type gets a case: long double is 16 bytes on GCC and
        // clang for x86, where a switch on 4 and 8 left it untyped. Wider than a
        // double is kept as a double, the widest a LogArgument holds, as the
        // std::format_args path does for __float128.
        if constexpr (sizeof(DecayedT) <= sizeof(float)) {
            arg.type = ArgType::FLOAT;
            arg.value.f = static_cast<float>(value);
        } else {
            arg.type = ArgType::DOUBLE;
            arg.value.d = static_cast<double>(value);
        }
    }
    else if constexpr (std::is_enum_v<DecayedT>) {
        enqueue_argument(arg, static_cast<std::underlying_type_t<DecayedT>>(value));
    }
    else if constexpr (std::is_same_v<DecayedT, std::chrono::system_clock::time_point>) {
        arg.type = ArgType::INT64_T;
        arg.value.i64 = std::chrono::duration_cast<std::chrono::nanoseconds>(value.time_since_epoch()).count();
    }
    else if constexpr (std::is_same_v<DecayedT, BinaryView>) {
        // Raw bytes: copied into the string ring like any other dynamic payload,
        // but without a terminator. The stored length is what makes them readable
        // back, since embedded NULs are legitimate payload. Stored even when empty
        // so shared-memory entries always carry a resolvable ring index rather
        // than a null pointer.
        arg.type = ArgType::BLOB;
        arg.value.dynamic_str = store_binary_in_queue(value);
    }
    else if constexpr (std::is_array_v<BareT> &&
                       std::is_same_v<std::remove_cv_t<std::remove_extent_t<BareT>>, char>) {
        // value may be cv-qualified (e.g. a volatile struct member); strip
        // qualifiers for the read since we only need a defensive snapshot.
        const char* data = const_cast<const char*>(static_cast<const volatile char*>(value));
        constexpr size_t extent = std::extent_v<BareT>;
        size_t length = strnlen(data, extent);
        arg.type = ArgType::STRING_DYNAMIC;
        arg.value.dynamic_str = store_string_in_queue(std::string_view{data, length});
    }
    else if constexpr (std::is_same_v<DecayedT, const char*>) {
        arg.type = ArgType::STRING_DYNAMIC;
        arg.value.dynamic_str = store_string_in_queue(value);
    }
    else if constexpr (std::is_same_v<DecayedT, char*>) {
        arg.type = ArgType::STRING_DYNAMIC;
        arg.value.dynamic_str = store_string_in_queue(value);
    }
    else if constexpr (std::is_same_v<DecayedT, std::string>) {
        // Dynamic string: copy to the string queue
        arg.type = ArgType::STRING_DYNAMIC;
        arg.value.dynamic_str = store_string_in_queue(value);
    }
    else if constexpr (std::is_same_v<DecayedT, std::string_view>) {
        // May view a literal or a temporary, with no way to tell, so copy it       
        arg.type = ArgType::STRING_DYNAMIC;
        arg.value.dynamic_str = store_string_in_queue(value);
    }
    else if constexpr (std::is_same_v<DecayedT, const void*>) {
        arg.type = ArgType::PTR;
        arg.value.ptr = const_cast<void*>(value);
    }
    else if constexpr (std::is_pointer_v<DecayedT>) {
        arg.type = ArgType::PTR;
        // Strip any cv-qualification on the pointee; we only store the
        // address, never dereference it, so const/volatile don't matter.
        arg.value.ptr = const_cast<void*>(static_cast<const volatile void*>(value));
    }
    else {
        // Custom type: convert to string
        arg.type = ArgType::STRING_DYNAMIC;
        arg.value.dynamic_str = store_string_in_queue(std::to_string(value));
    }
}

inline StringRef Logger::store_bytes_in_queue(const char* data, size_t size, bool terminate) {
    // slick-queue packs the reservation size into 16 bits, so an over-long
    // reservation would corrupt the write cursor. Truncate instead.
    uint32_t length = static_cast<uint32_t>(std::min<size_t>(size, kMaxPayloadBytes));
    const bool use_offsets = (entry_flags_ & kEntryOffsets) != 0;
    if (length == 0 && !use_offsets) {
        // Nothing to copy, and a length of 0 sends view_string_ref() scanning for
        // the NUL, which a lapping producer can overwrite in a ring slot. A
        // literal's NUL cannot be overwritten.
        return StringRef{{""}, 0};
    }
    // slick-queue rejects a zero-size reservation, so in shared mode an empty
    // unterminated payload still claims one byte. That keeps the invariant the
    // collector depends on (a stored reference always resolves to a real ring
    // slot) at the cost of one byte in a case that carries no data anyway.
    uint32_t reserved = std::max(1u, length + (terminate ? 1u : 0u));

    uint64_t start_index = string_queue_->reserve(reserved);

    char* dest = (*string_queue_)[start_index];
    if (length) {
        std::memcpy(dest, data, length);
    }
    if (terminate) {
        // Copy only the payload, then terminate explicitly.
        dest[length] = '\0';
    }
    string_queue_->publish(start_index, reserved);

    StringRef ref;
    if (use_offsets) {
        // Shared memory: hand out the ring index, which every attached process
        // can resolve against its own mapping. Tagged, so a ring record holding
        // it among addresses still tells it apart; the ring masks the tag off.
        ref.offset = start_index | detail::kStringRingRef;
    }
    else {
        ref.ptr = dest;
    }
    ref.length = length;
    return ref;
}

inline StringRef Logger::store_string_in_queue(std::string_view str) {
    // Strings are terminated: readers reach them through view_string_ref(), where
    // a length of 0 means "NUL-terminated, length unknown".
    return store_bytes_in_queue(str.data(), str.length(), true);
}

inline StringRef Logger::store_binary_in_queue(BinaryView payload) {
    // Binary payloads are not terminated. view_binary() treats the stored length
    // as authoritative (a payload can contain NUL bytes, so a terminator would
    // mean nothing to a reader), and skipping it saves a byte of ring space and
    // a store per binary argument.
    return store_bytes_in_queue(reinterpret_cast<const char*>(payload.data), payload.size, false);
}

inline uint8_t Logger::enqueue_format_args(LogArgument* out, std::format_args fa) {
    detail::rendered_format_args rendered; // enqueue_argument() copies each string at once
    return unpack_format_args(out, fa, rendered, [this](LogArgument& arg, auto&& value) {
        enqueue_argument(arg, std::forward<decltype(value)>(value));
    });
}

namespace detail {
/// Render argument @p index of @p fa the way "{index}" would print it, for arguments that
/// arrive as a handle: a custom type, or __int128 under libc++ and newer libstdc++. Their
/// formatter needs a format_context, which only the library can build.
SLICK_LOGGER_NOINLINE inline std::string_view render_format_arg(rendered_format_args& rendered, std::format_args fa,
                                                               size_t index) noexcept {
    try {
        if (!rendered) {
            rendered = std::make_unique<std::string[]>(SLICK_LOGGER_MAX_ARGS);
        }
        std::string& text = rendered[index];
        char spec[24] = {'{'};
        char* end = std::to_chars(spec + 1, spec + sizeof(spec) - 1, index).ptr;
        *end++ = '}';
        std::vformat_to(std::back_inserter(text), std::string_view(spec, static_cast<size_t>(end - spec)), fa);
        return text;
    } catch (...) {
        return "<handle>"; // a throwing formatter must not fail the log call
    }
}
} // namespace detail

template<typename Put>
inline uint8_t Logger::unpack_format_args(LogArgument* out, std::format_args fa,
                                          detail::rendered_format_args& rendered, Put&& put) {
    size_t arg_idx = 0;
    while (arg_idx < SLICK_LOGGER_MAX_ARGS) {
        auto arg = fa.get(arg_idx);
        bool is_monostate = false;
        std::visit_format_arg([&]<typename T>(T&& v) {
            using DT = std::decay_t<T>;
            if constexpr (std::is_same_v<DT, std::monostate>) {
                is_monostate = true;
            } else if constexpr (std::is_same_v<DT, typename std::basic_format_arg<std::format_context>::handle>) {
                put(out[arg_idx], detail::render_format_arg(rendered, fa, arg_idx));
#ifdef __SIZEOF_INT128__
            } else if constexpr (std::is_same_v<DT, detail::int128_t>) {
                put(out[arg_idx], static_cast<long long>(v));
            } else if constexpr (std::is_same_v<DT, detail::uint128_t>) {
                put(out[arg_idx], static_cast<unsigned long long>(v));
#endif
            } else if constexpr (is_float128_v<DT>) {
                put(out[arg_idx], static_cast<double>(v));
            } else {
                put(out[arg_idx], std::forward<T>(v));
            }
        }, arg);
        if (is_monostate) break;
        ++arg_idx;
    }
    return static_cast<uint8_t>(arg_idx);
}

inline void Logger::shutdown(bool clear_sinks) {
    if (running_.load(std::memory_order_relaxed)) {
        if (registry_slot_ != kNoSlot) {
            // On Windows a producer's segment goes away with its last handle, so
            // give an attached collector a moment to take what is in it.
            wait_for_collector(std::chrono::milliseconds(1000));
        }
        running_.store(false, std::memory_order_release);
        // The writer thread may be parked. atomic::wait has no timeout, so it
        // only ever resumes because the token changed. Without this the join
        // below would block until something else happened to be logged.
        force_wake_writer();
        if (writer_thread_.joinable()) {
            writer_thread_.join();
        }
        // Must be joined before the queues are released below: the statistics
        // thread dereferences both of them on every tick. It notices running_
        // within one sample tick, so this never blocks for long.
        if (stats_thread_.joinable()) {
            stats_thread_.join();
        }
    }
    if (stats_stream_.is_open()) {
        stats_stream_.flush();
        stats_stream_.close();
    }
    stats_enabled_ = false;
    // Dropped here rather than only in reset(), because shutdown() is what turns
    // statistics off and stats_snapshot() documents a zeroed LogStats for a logger
    // with them disabled. Left in place, the last snapshot of a finished run would
    // stay readable afterwards and, since init() shuts down first, would resurface as
    // live-looking data after a re-init with statistics off, or after an init()
    // that threw out of open_stats_csv(). The statistics thread was joined above,
    // so nothing can publish a new snapshot over this one.
    stats_latest_.store(nullptr, std::memory_order_release);
    stats_file_.clear();
    stats_interval_ms_ = 0;
    stats_sample_interval_ms_ = 0;
    stats_max_file_size_ = 0;
    
    if (clear_sinks) {
        // Release sinks to free file handles and other resources, and to detach
        // any handle the caller still holds. Safe here: the writer thread, the
        // only other user of sinks_, has been joined above.
        release_sinks();
    }
    // Destroying a shared queue only unmaps it: since slick-queue 2.3.0 no queue
    // shm_unlink()s its segment, not even the one that created it. Unlinking frees
    // the name while existing mappings stay valid, so a creator that unlinked on
    // exit would strand every process still attached: newcomers would create a
    // fresh segment under the same name and their entries would silently vanish.
    // The name therefore persists until removed (see the POSIX cleanup note in the
    // README), and this process's mapping is released here like any other.
    log_queue_.reset();
    string_queue_.reset();
    // Generation first: a thread-exit hook or a ring cached by a thread checks it
    // before touching the registry. The rings go with their slots.
    ring_generation_.fetch_add(1, std::memory_order_acq_rel);
    if (ring_in_shm_ && ring_slots_) {
        for (uint32_t i = 0; i < max_thread_rings_; ++i) {
            ring_slots_[i].ring.store(nullptr, std::memory_order_relaxed); // the segment's, not the slot's
        }
    }
    ring_views_.reset();
    ring_slots_.reset();
    ring_slots_used_.store(0, std::memory_order_relaxed);
    for (detail::ring_fallback* node = ring_fallbacks_.exchange(nullptr, std::memory_order_acq_rel); node;) {
        detail::ring_fallback* const next = node->next;
        delete node;
        node = next;
    }
    thread_rings_ = false;
    local_rings_ = false;
    close_registry();
    ring_in_shm_ = false;
    spill_route_base_ = 0;
    spill_route_shift_ = 0;
    spill_progress_ = &read_index_;
    string_epoch_ = &ring_string_epoch_;
    shared_head_ready_ = false;
    shared_gate_ring_ = nullptr;
    shared_gate_view_ = nullptr;

    mode_ = QueueMode::Local;
    entry_flags_ = 0;
    pid_ = 0;
    std::memset(tag_, 0, sizeof(tag_));
    shm_name_.clear();
    collect_backlog_ = true;
    stalled_entry_timeout_ms_ = 0;
}

inline Logger::~Logger() {
    shutdown();
}

inline void Logger::flush() {
    if (!running_.load(std::memory_order_relaxed) || !log_queue_) {
        return;
    }
    if (mode_ == QueueMode::SharedProducer) {
        // No local writer thread, and only the collector process can observe an
        // entry reaching a sink. With thread rings, wait for it to take
        // everything logged so far; without, publishing is all this process
        // can guarantee.
        if (registry_slot_ != kNoSlot) {
            wait_for_collector(std::chrono::milliseconds(0));
        }
        return;
    }
    // Snapshot the write cursor: any entry reserved before this point has
    // already been assigned an index below drain_target.
    const uint64_t drain_target = log_queue_->initial_reading_index();
    // Thread rings too: a record's space is released only once it was dispatched.
    std::vector<std::pair<const detail::producer_ring*, uint64_t>> ring_targets;
    if (thread_rings_) {
        const uint32_t used = ring_slots_used_.load(std::memory_order_acquire);
        ring_targets.reserve(used);
        for (uint32_t i = 0; i < used; ++i) {
            if (const detail::producer_ring* ring = ring_slots_[i].ring.load(std::memory_order_acquire)) {
                ring_targets.emplace_back(ring, ring->written());
            }
        }
    }
    // Wait until the writer thread's read cursor reaches drain_target.
    force_wake_writer(); // the entries may have arrived while the writer was parked
    wait_until_ready([&] {
        for (const auto& [ring, target] : ring_targets) {
            if (ring->released() < target) {
                return false;
            }
        }
        return read_index_.load(std::memory_order_relaxed) >= drain_target;
    });

    // Consuming an entry only hands it to a sink; the sink may still be holding it
    // in a stream buffer. Ask the writer thread, the only thread allowed to touch
    // the sinks, to flush, and wait for it to acknowledge this request.
    const uint64_t generation = flush_request_.fetch_add(1, std::memory_order_acq_rel) + 1;
    force_wake_writer(); // it may be parked, and would not see the request otherwise
    wait_until_ready([&] { return flush_done_.load(std::memory_order_acquire) >= generation; });
}

inline void Logger::reset() {
    shutdown();
    // Reset all state for fresh initialization
    log_file_.clear();
    read_index_.store(0, std::memory_order_relaxed);
    log_level_.store(LogLevel::L_TRACE);
    source_location_options_.store(kSourceLocationEnabled, std::memory_order_relaxed);
    // Cleared for the same reason as log_level_ above. init(config) treats an
    // empty config.pattern as "leave the current default alone", so a pattern
    // surviving reset() would silently reappear on sinks registered by the next
    // init(), which is the cross-contamination reset() exists to avoid.
    default_pattern_ = nullptr;
    // Back to system_clock, for the same reason. Only here, never in shutdown():
    // the retired ones may be freed now because reset(), like the rest of this
    // function, presumes no thread is still logging.
    active_timestamper_.store(nullptr, std::memory_order_relaxed);
    timestamper_.reset();
    retired_timestampers_.clear();

    // shutdown() has joined the writer thread, so nothing else can be touching the
    // wake and flush state by now. None of this is required for correctness: the
    // counters are monotonic, the writer compares flush_request_ against
    // flush_done_ for inequality rather than order (so it resynchronises on its
    // first iteration whatever they hold), and wake_token_ is only ever compared
    // for change. Clearing them simply leaves a reused Logger indistinguishable
    // from a fresh one, which makes init()/reset() cycles easier to reason about.
    // Keep flush_request_ and flush_done_ together all the same, so the
    // flush_done_ <= flush_request_ invariant is obvious at a glance.
    flush_request_.store(0, std::memory_order_relaxed);
    flush_done_.store(0, std::memory_order_relaxed);
    wake_token_.store(0, std::memory_order_relaxed);
    writer_parked_.store(false, std::memory_order_relaxed);

    // Same reasoning: shutdown() above joined the statistics thread, so nothing
    // else can be touching any of this, and clearing it leaves a reused Logger
    // indistinguishable from a fresh one. The published snapshot is not among
    // them: shutdown() drops that itself, so it is gone for every caller, not
    // just the ones that go on to reset().
    stats_previous_ = LogStats{};
    stats_has_previous_ = false;
    stats_string_frontier_.store(0, std::memory_order_relaxed);
    stats_gen_entry_ = 0;
    stats_gen_string_ = 0;
    stats_gen_open_ = false;
    stats_gen_rings_.clear();
    stats_seen_epoch_ = UINT64_MAX;
    stats_depth_max_ = 0;
    stats_depth_sum_ = 0;
    stats_sample_count_ = 0;
    stats_string_inflight_max_ = 0;
    stats_string_last_ = 0;
    stats_string_seen_ = false;
    stats_bytes_written_ = 0;
    stats_write_failed_ = false;
}

inline Logger::DrainResult Logger::drain_pending() {
    if (thread_rings_ || registry_) { // a collector reads producer processes' rings
        return drain_sources();
    }
    // read() takes a plain uint64_t& and advances it in place. The atomic must
    // not be passed directly: queue also has a read(std::atomic<uint64_t>&)
    // overload for multiple consumers sharing one cursor, and binding that by
    // accident would change how slots are claimed. So the cursor is round-tripped
    // through a local and republished at exactly the point read() used to move it.
    uint64_t cursor = read_index_.load(std::memory_order_relaxed);
    auto [entry_ptr, count] = log_queue_->read(cursor);
    read_index_.store(cursor, std::memory_order_relaxed);

    if (entry_ptr && count) {
        // read() leaves the cursor just past what it returned, and every entry is
        // reserved as exactly one slot.
        if (snapshot_entry(entry_scratch_, *entry_ptr, cursor - 1)) {
            dispatch_entry(entry_scratch_);
        }

        if (stats_enabled_ && string_queue_) {
            // Placed after the dispatch: the promotion below means "the writer is
            // done with everything under this position", which is only true once
            // the batch has actually been written.
            advance_string_frontier();
        }
        stalled_since_ = {};
        return DrainResult::Wrote;
    }

    // A producer process killed between reserve() and publish() leaves a hole that
    // read() will never return, stalling every entry behind it. Only shared queues
    // can be orphaned this way, so the recovery is scoped to the collector role.
    const bool recover_stalls = (mode_ == QueueMode::SharedCollector) && stalled_entry_timeout_ms_ > 0;
    if (!recover_stalls || log_queue_->initial_reading_index() <= cursor) {
        stalled_since_ = {};
        return DrainResult::Idle;
    }

    // Entries are reserved ahead of us but this slot never got published.
    const auto now = std::chrono::steady_clock::now();
    if (stalled_since_ == std::chrono::steady_clock::time_point{}) {
        stalled_since_ = now;
        return DrainResult::WaitingOnStall;
    }
    if (now - stalled_since_ < std::chrono::milliseconds(stalled_entry_timeout_ms_)) {
        return DrainResult::WaitingOnStall;
    }

    read_index_.store(cursor + 1, std::memory_order_relaxed); // abandon the stalled slot
    stalled_since_ = {};
    return DrainResult::SkippedStalled;
}

inline Logger::DrainResult Logger::drain_sources() {
    // The shared queue holds the threads past max_thread_rings and spills from
    // full rings. read_index_ stays on a held entry until it is dispatched, so
    // flush(), park_writer() and spilling threads still see it as pending.
    if (!shared_head_ready_) {
        load_shared_head();
    }
    // A spilled entry waiting on its ring is left out of the merge until then,
    // and whatever queued behind it waits with it. That ring skips its poll
    // interval meanwhile, or the writer would idle on records it is not reading.
    const bool shared_open = shared_head_ready_ && shared_head_released();
    const detail::ring_view* const urgent = shared_head_ready_ && !shared_open ? shared_gate_view_ : nullptr;

    // Each source is in order, so the oldest entry overall is the oldest head.
    int64_t now_ns = INT64_MIN; // read once, only if a ring needs it
    bool polling = false;
    // A source is compared only once there is one: UINT64_MAX is a timestamp
    // like any other, so it cannot double as "none yet".
    detail::ring_view* best = nullptr;
    uint64_t best_ts = UINT64_MAX;
    uint64_t next_ts = UINT64_MAX; // the oldest head of every other source, if any
    const auto consider = [&](detail::ring_view& view, detail::thread_ring_slot* slot) {
        if (!view.head && !load_ring_head(view, slot, &view == urgent, now_ns, polling)) {
            return;
        }
        if (!best || view.head_timestamp < best_ts) {
            next_ts = best_ts;
            best_ts = view.head_timestamp;
            best = &view;
        } else if (view.head_timestamp < next_ts) {
            next_ts = view.head_timestamp;
        }
    };
    const uint32_t used = ring_slots_used_.load(std::memory_order_acquire);
    for (uint32_t i = 0; i < used; ++i) {
        consider(ring_views_[i], &ring_slots_[i]);
    }
    for (detail::ring_view* view : remote_views_) {
        consider(*view, nullptr);
    }

    if (shared_open) {
        if (!best || shared_head_.timestamp < best_ts) {
            // A run from the shared queue, until a ring's head is older. Under
            // overload most entries are spills, so this is most of the work.
            do {
                dispatch_entry(shared_head_);
                shared_head_ready_ = false;
                read_index_.store(shared_cursor_, std::memory_order_relaxed);
                if (stats_enabled_ && string_queue_) {
                    advance_string_frontier();
                }
            } while (load_shared_head() && shared_head_released() && (!best || shared_head_.timestamp < best_ts));
            publish_shared_cursor();
            return DrainResult::Wrote;
        }
        const uint64_t shared_ts = shared_head_.timestamp; // LogEntry is packed: no reference to its fields
        next_ts = std::min(next_ts, shared_ts);
    }
    // A hole a dead producer process left in the shared queue blocks it, never the rings.
    const DrainResult stall = !shared_head_ready_ && mode_ == QueueMode::SharedCollector ? shared_queue_stall()
                                                                                         : DrainResult::Idle;
    if (stall == DrainResult::SkippedStalled) {
        return stall;
    }
    if (!best) {
        return polling ? DrainResult::Polling : stall;
    }
    // A run from the oldest ring, until another source's head is older.
    do {
        dispatch_ring_head(*best);
    } while (best->head && best->head_timestamp <= next_ts);
    // A ring run moves the frontier only when a ring record has strings in the
    // string ring: a mark is pending, or one was raised since the last look.
    if (stats_enabled_ && string_queue_ &&
        (!stats_gen_rings_.empty() || string_epoch_->load(std::memory_order_relaxed) != stats_seen_epoch_)) {
        advance_string_frontier();
    }
    return DrainResult::Wrote;
}

inline bool Logger::load_shared_head() {
    auto [entry_ptr, count] = log_queue_->read(shared_cursor_);
    if (entry_ptr && count) {
        shared_head_ready_ = snapshot_entry(shared_head_, *entry_ptr, shared_cursor_ - 1);
        stalled_since_ = {};
        shared_gate_ring_ = nullptr;
        shared_gate_view_ = nullptr;
        if (shared_head_ready_ && (shared_head_.flags & kEntrySpilled)) {
            resolve_spill();
        }
    }
    // Stored only when it moved: spilling threads poll this line.
    if (!shared_head_ready_ && read_index_.load(std::memory_order_relaxed) != shared_cursor_) {
        read_index_.store(shared_cursor_, std::memory_order_relaxed);
        publish_shared_cursor();
    }
    return shared_head_ready_;
}

inline void Logger::resolve_spill() {
    shared_head_.flags = static_cast<uint8_t>(shared_head_.flags & ~kEntrySpilled);
    if (!remote_) {
        // Local mode: the route is the thread's slot, in pid.
        const uint32_t route = shared_head_.pid;
        shared_head_.pid = 0;
        if (ring_slots_ && route < max_thread_rings_) {
            shared_gate_ring_ = ring_slots_[route].ring.load(std::memory_order_acquire);
            shared_gate_view_ = &ring_views_[route];
        }
        return;
    }
    // A producer process: the route holds registry slot, ring and generation.
    // The entry's pid is already the producer's.
    const uint32_t route = spilled_route_;
    const uint32_t index = route & (detail::shm_registry::kSlotCount - 1);
    const uint32_t ring = (route >> detail::kRouteSlotBits) & (detail::shm_ring_segment::kMaxRings - 1);
    const uint32_t generation = route >> (detail::kRouteSlotBits + detail::kRouteRingBits);
    detail::remote_producer& producer = remote_[index];
    if (!producer.views) {
        // Spilled before the collector's next look: its ring records come first.
        attach_producer(index, false);
    }
    if (producer.views && (producer.generation & detail::kRouteGenerationMask) == generation &&
        ring < producer.ring_count) {
        shared_gate_view_ = &producer.views[ring];
        shared_gate_ring_ = shared_gate_view_->ring;
    }
    // Otherwise the producer is gone, and it was drained before it went, so
    // there is nothing to wait for.
}

inline Logger::DrainResult Logger::shared_queue_stall() {
    // A producer process killed between reserve() and publish() leaves a hole that
    // read() will never return, stalling every entry behind it.
    if (stalled_entry_timeout_ms_ == 0 || log_queue_->initial_reading_index() <= shared_cursor_) {
        stalled_since_ = {};
        return DrainResult::Idle;
    }
    const auto now = std::chrono::steady_clock::now();
    if (stalled_since_ == std::chrono::steady_clock::time_point{}) {
        stalled_since_ = now;
        return DrainResult::WaitingOnStall;
    }
    if (now - stalled_since_ < std::chrono::milliseconds(stalled_entry_timeout_ms_)) {
        return DrainResult::WaitingOnStall;
    }
    read_index_.store(++shared_cursor_, std::memory_order_relaxed); // abandon the stalled slot
    publish_shared_cursor();
    stalled_since_ = {};
    return DrainResult::SkippedStalled;
}

inline void Logger::publish_shared_cursor() noexcept {
    if (registry_) {
        registry_->read_index.store(read_index_.load(std::memory_order_relaxed), std::memory_order_release);
    }
}

inline bool Logger::load_ring_head(detail::ring_view& view, detail::thread_ring_slot* slot, bool urgent,
                                   int64_t& now_ns, bool& polling) {
    using slot_t = detail::thread_ring_slot;
    const auto now = [&now_ns]() noexcept {
        if (now_ns == INT64_MIN) {
            now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        }
        return now_ns;
    };
    if (!view.ring || view.reader.batch_done()) {
        uint32_t state = slot_t::kActive; // a producer process's rings are set up when attached
        if (slot) {
            state = slot->state.load(std::memory_order_acquire);
            if (state < slot_t::kActive) {
                return false; // free, or a thread is still setting it up
            }
            if (!view.ring) {
                // A slot keeps its ring for every later thread, so this happens once.
                view.ring = slot->ring.load(std::memory_order_acquire);
                view.reader = detail::ring_reader(*view.ring);
            }
        }
        // Right after a non-empty batch the producer is likely still writing:
        // leave its lines alone for the poll interval, unless a spill waits on it.
        if (view.gated && !urgent && now() - view.last_poll_ns < ring_poll_interval_ns_) {
            polling = true;
            return false;
        }
        if (!view.reader.refresh()) {
            view.gated = false;
            if (state == slot_t::kOrphaned) {
                // Drained: free it for the next thread, unless one already took it over.
                uint32_t expected = slot_t::kOrphaned;
                slot->state.compare_exchange_strong(expected, slot_t::kFree, std::memory_order_release,
                                                    std::memory_order_relaxed);
            }
            return false;
        }
        if (ring_poll_interval_ns_ > 0) {
            view.gated = true;
            view.last_poll_ns = now();
        }
    }
    return view.hold_next();
}

inline void Logger::dispatch_ring_head(detail::ring_view& view) {
    constexpr size_t kHeader = detail::kEntryHeaderBytes;
    if (view.head_size >= kHeader) {
        // Sinks get a full LogEntry they can copy, never the shorter record.
        uint8_t arg_count;
        std::memcpy(&arg_count, view.head + offsetof(LogEntry, arg_count), 1);
        arg_count = static_cast<uint8_t>(std::min<size_t>(
            {arg_count, (view.head_size - kHeader) / sizeof(LogArgument), SLICK_LOGGER_MAX_ARGS}));
        LogEntry& copy = entry_scratch_;
        std::memcpy(static_cast<void*>(&copy), view.head, kHeader + arg_count * sizeof(LogArgument));
        copy.arg_count = arg_count;
        if (view.remote) {
            resolve_remote_record(copy, view);
        }
        dispatch_entry(copy);
    }
    // Strings live in the record, so its space goes back only now.
    view.head = nullptr;
    view.reader.pop();
    view.reader.release();
    if (!view.reader.batch_done()) {
        view.hold_next();
    }
}

inline void Logger::resolve_remote_record(LogEntry& entry, const detail::ring_view& view) const noexcept {
    // The producer wrote addresses in its own mapping of the segment. Shifted into
    // this one, each must still lie inside its record, or it is dropped unread.
    const uintptr_t begin = reinterpret_cast<uintptr_t>(view.head);
    const uintptr_t end = begin + view.head_size;
    const auto resolve = [&](StringRef& ref) noexcept {
        if (ref.length == 0) {
            ref.ptr = "";
            return;
        }
        const uint64_t value = ref.offset;
        if (value & detail::kStringRingRef) {
            ref.ptr = (*string_queue_)[value]; // too big for the ring, so in the shared string ring
            return;
        }
        const uintptr_t at = static_cast<uintptr_t>(value) + view.delta;
        if (at < begin || at > end || end - at < ref.length) {
            ref.ptr = "";
            ref.length = 0;
            return;
        }
        ref.ptr = reinterpret_cast<const char*>(at);
    };
    resolve(entry.format);
    if (entry.flags & kEntryHasSourceLocation) {
        resolve(entry.file);
    }
    for (uint8_t i = 0; i < entry.arg_count; ++i) {
        LogArgument& arg = entry.args[i];
        if (arg.type == ArgType::STRING_DYNAMIC || arg.type == ArgType::STRING_LITERAL || arg.type == ArgType::BLOB) {
            resolve(arg.value.dynamic_str);
        }
    }
    entry.flags = static_cast<uint8_t>(entry.flags & ~(kEntryOffsets | kEntryStaticFormat | kEntrySpilled));
}

inline bool Logger::thread_rings_pending() const noexcept {
    if (shared_head_ready_) {
        return true;
    }
    const uint32_t used = ring_slots_used_.load(std::memory_order_acquire);
    for (uint32_t i = 0; i < used; ++i) {
        const detail::producer_ring* ring = ring_slots_[i].ring.load(std::memory_order_acquire);
        if (ring && ring->written() != ring->released()) {
            return true;
        }
    }
    return false;
}

inline bool Logger::shared_head_released() const noexcept {
    // Not a spill, or its ring is gone: nothing to wait for.
    return !shared_gate_ring_ || shared_gate_ring_->released() >= shared_gate_ring_->spill_gate();
}

inline Logger::ring_totals Logger::thread_ring_totals() const noexcept {
    ring_totals totals;
    const uint32_t used = ring_slots_used_.load(std::memory_order_acquire);
    for (uint32_t i = 0; i < used; ++i) {
        if (const detail::producer_ring* ring = ring_slots_[i].ring.load(std::memory_order_acquire)) {
            totals.consumed += ring->released_records(); // before records(), so depth never reads negative
            totals.produced += ring->records();
            totals.dropped += ring->drops();
            ++totals.rings;
        }
    }
    if (registry_) {
        // A collector's view of producer processes, refreshed by its writer.
        totals.consumed += remote_consumed_.load(std::memory_order_relaxed);
        totals.produced += remote_produced_.load(std::memory_order_relaxed);
        totals.dropped += remote_dropped_.load(std::memory_order_relaxed);
        totals.rings += remote_rings_.load(std::memory_order_relaxed);
    }
    return totals;
}

inline void Logger::writer_thread_func() {
    stalled_since_ = {};

    // Sinks are flushed when the queue runs dry, not after every batch. Flushing
    // per batch would mean one fflush per entry whenever the writer thread keeps
    // up with the producers, which costs far more than formatting the entry.
    // Draining to empty and then flushing keeps what callers can observe (once
    // the logger is caught up, everything logged is on disk) while letting a
    // burst share a single flush.
    bool sinks_dirty = false;

    // Idle backoff. std::this_thread::sleep_for is not used here: Windows'
    // default timer resolution is ~15.6ms, so a "1ms" sleep parks the thread for
    // ~15.6ms and puts that much latency between a log call and the entry
    // reaching its sink. Instead the thread stays hot for a short burst, which
    // covers the gaps in an active logging stream, and then parks on wake_token_
    // until a producer, a flush request, or shutdown releases it.
    static constexpr uint32_t kIdleYieldLimit = 64;
    uint32_t idle_yields = 0;

    // Parking only works when the producers share this process: writer_parked_
    // lives in this address space, and neither WaitOnAddress nor a futex on a
    // private mapping can be signalled by another process. A collector therefore
    // keeps polling for entries that cross a process boundary. mode_ is fixed
    // before this thread starts and does not change while it runs.
    const bool can_park = (mode_ == QueueMode::Local);
    // A collector also watches the registry for producer processes. Under load it
    // looks every kScanRuns runs, so the clock read stays off the per-run cost.
    const bool collector = registry_ != nullptr;
    constexpr uint32_t kScanRuns = 256;
    uint32_t runs = 0;

    while (running_.load(std::memory_order_relaxed)) {
        // Read the request before flushing so a request arriving mid-flush is not
        // mistaken for one this flush already covered.
        const uint64_t flush_requested = flush_request_.load(std::memory_order_acquire);
        if (flush_requested != flush_done_.load(std::memory_order_relaxed) &&
            (!collector || remote_flush_ready(flush_requested))) {
            flush_sinks();
            sinks_dirty = false;
            flush_done_.store(flush_requested, std::memory_order_release);
        }

        const DrainResult result = drain_pending();
        if (collector && (result != DrainResult::Wrote || ++runs == kScanRuns)) {
            runs = 0;
            poll_registry();
        }
        switch (result) {
        case DrainResult::Wrote:
            sinks_dirty = true;
            idle_yields = 0;
            break;
        case DrainResult::SkippedStalled:
            log(LogLevel::L_WARN, "SlickLogger: skipped an unpublished log entry, "
                                  "a producer process likely died mid-write");
            idle_yields = 0;
            break;
        case DrainResult::WaitingOnStall:
            // A dead producer's slot clears by timeout rather than by a wake-up,
            // so this must keep re-checking instead of parking. It is a rare,
            // multi-second path where the coarse sleep does no harm.
            if (sinks_dirty) {
                flush_sinks();
                sinks_dirty = false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            break;
        case DrainResult::Polling:
            // A busy ring is due again within microseconds. Spin: a yield can give
            // the core away for a whole scheduler quantum while the ring fills.
            for (int i = 0; i < 16; ++i) {
                detail::cpu_pause();
            }
            break;
        case DrainResult::Idle:
            if (sinks_dirty) {
                flush_sinks(); // caught up: make everything written so far visible
                sinks_dirty = false;
            }
            if (idle_yields < kIdleYieldLimit) {
                ++idle_yields;
                std::this_thread::yield();
            } else if (can_park) {
                park_writer();
                idle_yields = 0;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            break;
        }
    }

    // Drain remaining messages after running_ becomes false. A hole must be
    // abandoned here too, not just waited out: entries published behind it are
    // still valid and would otherwise be lost on shutdown. Skipping cannot loop
    // forever because every skip advances read_index_ toward the write cursor.
    // Nothing is logged about a skip during the drain, because running_ is already
    // false and the entry could never be consumed.
    stalled_since_ = {};
    ring_poll_interval_ns_ = 0; // nothing left to protect: drain the rings straight through
    if (collector) {
        scan_registry(false); // producers that came or went since the last look
    }
    while (true) {
        const DrainResult result = drain_pending();
        if (result == DrainResult::Idle) {
            break;
        }
        if (result == DrainResult::WaitingOnStall) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    if (collector) {
        scan_registry(false); // free the closing producers drained just now
    }

    // The writer thread owns the sinks, so this final flush is the last chance to
    // get the drained entries onto disk before shutdown() joins and returns.
    flush_sinks();
    flush_done_.store(flush_request_.load(std::memory_order_acquire), std::memory_order_release);
}

inline void Logger::rebase_entry(LogEntry& entry) const noexcept {
    // Every ring copy carries its true length, so 0 can only be an empty string.
    // It is pointed at a literal rather than at its slot: view_string_ref() takes
    // length 0 to mean "scan for the NUL", and a producer that laps the ring can
    // overwrite the one the slot held.
    const auto resolve = [this](StringRef& ref) noexcept {
        ref.ptr = ref.length ? (*string_queue_)[ref.offset] : "";
    };
    resolve(entry.format);
    if (entry.flags & kEntryHasSourceLocation) {
        resolve(entry.file);
    }
    for (uint8_t i = 0; i < entry.arg_count; ++i) {
        LogArgument& arg = entry.args[i];
        if (arg.type == ArgType::STRING_DYNAMIC || arg.type == ArgType::STRING_LITERAL ||
            arg.type == ArgType::BLOB) {
            resolve(arg.value.dynamic_str);
        }
    }
    // The format now sits in this process's ring, whatever the producer claimed.
    entry.flags &= static_cast<uint8_t>(~(kEntryOffsets | kEntryStaticFormat));
}

inline bool Logger::snapshot_entry(LogEntry& copy, const LogEntry& slot, uint64_t index) {
    // The ring never blocks a producer, so one that has lapped the writer thread
    // can be rewriting this slot while it is read. Formatting the slot in place
    // can size a line from one entry and fill it from the next, overrunning the
    // line buffer. So the header and the arguments it claims are copied out, and
    // the copy is used only if it provably predates any rewrite.
    //
    // Copying memory another thread may be writing is the formal data race every
    // seqlock reader has; the check below is what decides whether to trust it.
    // Through void*: LogEntry's member initializers make it non-trivial to GCC,
    // but its bytes are what the ring holds, and copying them is the point.
    std::memcpy(static_cast<void*>(&copy), static_cast<const void*>(&slot), offsetof(LogEntry, args));
    // A torn header can claim any count, and nothing may index past args[].
    copy.arg_count = std::min<uint8_t>(copy.arg_count, SLICK_LOGGER_MAX_ARGS);
    std::memcpy(copy.args, slot.args, copy.arg_count * sizeof(LogArgument));

    // Pairs with the release fence after reserve() in log_to_sink_with_location():
    // had the copy read anything a later producer wrote, that producer's
    // announcement would be visible below. The slot is next used by reservation
    // index + size(), so the copy is whole while nothing has reached it. In Local
    // mode the page cursor answers that at page granularity (an entry within a
    // page of being lapped is dropped a little early) without touching the line
    // producers reserve on; shared mode has only the reservation cursor itself.
    std::atomic_thread_fence(std::memory_order_acquire);
    const uint64_t next_use = index + log_queue_->size();
    const bool rewritten = mode_ == QueueMode::Local
        ? entry_page_cursor_.page.load(std::memory_order_relaxed) >= (next_use >> entry_page_shift_)
        : log_queue_->initial_reading_index() > next_use;
    if (rewritten) [[unlikely]] {
        if constexpr (kLossDetectionEnabled) {
            torn_entry_count_.store(torn_entry_count_.load(std::memory_order_relaxed) + 1,
                                    std::memory_order_relaxed);
        }
        return false;
    }
    if ((copy.flags & kEntrySpilled) && remote_) {
        // A producer process's spill: its route is in the lengths' high halves.
        spilled_route_ = (copy.format.length >> 16) | (copy.file.length & 0xFFFF0000u);
        copy.format.length &= 0xFFFFu;
        copy.file.length &= 0xFFFFu;
    }
    if (copy.flags & kEntryOffsets) {
        // Came from shared memory: turn the ring indices into addresses valid
        // here, so sinks always see resolved pointers.
        rebase_entry(copy);
    }
    return true;
}

inline void Logger::flush_sinks() {
    for (auto& sink : sinks_) {
        if (sink) {
            sink->flush();
        }
    }
}

template<typename Predicate>
inline void Logger::wait_until_ready(Predicate ready) {
    // Long enough to cover a normal drain without sleeping, short enough that a
    // slow wait stops burning a core.
    static constexpr uint32_t kCallerYieldLimit = 1024;
    for (uint32_t spins = 0; ; ++spins) {
        if (ready() || !running_.load(std::memory_order_relaxed)) {
            return;
        }
        if (spins < kCallerYieldLimit) {
            std::this_thread::yield();
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

inline void Logger::wake_writer() noexcept {
    if (writer_parked_.load(std::memory_order_seq_cst)) [[unlikely]] {
        force_wake_writer();
    }
}

inline void Logger::force_wake_writer() noexcept {
    wake_token_.fetch_add(1, std::memory_order_release);
    wake_token_.notify_all();
}

inline void Logger::park_writer() {
    // Read the token before announcing the park: a producer that bumps it in the
    // window between here and wait() leaves the value different from the one
    // passed in, so wait() returns immediately instead of missing the wake-up.
    const uint32_t token = wake_token_.load(std::memory_order_acquire);
    writer_parked_.store(true, std::memory_order_seq_cst);
    if (thread_rings_) {
        // Ring producers publish with a plain store and then read writer_parked_;
        // this is the fence they skip. See detail::writer_barrier_available().
        if (ring_fence_) {
            std::atomic_thread_fence(std::memory_order_seq_cst);
        } else {
            detail::writer_barrier();
        }
    }

    // Re-check everything the park waits for. Anything that became true before
    // writer_parked_ became visible would otherwise never wake us.
    const bool work_pending =
        !running_.load(std::memory_order_relaxed) ||
        flush_request_.load(std::memory_order_acquire) != flush_done_.load(std::memory_order_relaxed) ||
        (log_queue_ && log_queue_->initial_reading_index() !=
                           read_index_.load(std::memory_order_relaxed)) ||
        (thread_rings_ && thread_rings_pending());

    if (!work_pending) {
        wake_token_.wait(token, std::memory_order_acquire);
    }
    writer_parked_.store(false, std::memory_order_release);
}

inline void Logger::dispatch_entry(const LogEntry& entry) {
    // Lets the sinks share one formatting of this entry's message: the first to
    // need it formats it, the rest reuse it, and none pays if none needs it.
    const detail::dispatch_scope scope(dispatch_message_, entry);
    if (entry.sink_index >= 0 && static_cast<size_t>(entry.sink_index) < sinks_.size()) {
        // Write to specific sink
        auto& sink = sinks_[entry.sink_index];
        if (entry.level < sink->min_level()) {
            return; // Skip if log level is below sink's minimum level
        }
        sink->write(entry);
    }
    else {
        // Write to all non-dedicated sinks
        for (auto& sink : sinks_) {
            if (entry.level < sink->min_level() || sink->is_dedicated()) {
                continue; // Skip if log level is below sink's minimum level or sink is dedicated
            }
            sink->write(entry);
        }
    }
}

inline size_t Logger::round_up_to_power_of_2(size_t value) noexcept {
    if (value & (value - 1)) {
        // Round up to next power of 2
        size_t temp = value;
        temp--;
        temp |= temp >> 1;
        temp |= temp >> 2;
        temp |= temp >> 4;
        temp |= temp >> 8;
        temp |= temp >> 16;

#if defined(_M_X64) || defined(__x86_64__)
        if constexpr (sizeof(size_t) > 4) {
            temp |= temp >> 32;
        }
#endif
        return temp + 1;
    }
    return value; // Already a power of 2
}

inline uint32_t Logger::normalize_items_per_slot(size_t requested, size_t string_buffer_size) noexcept {
    // slick-queue throws on anything but a power of 2 no larger than the ring, and a
    // configuration mistake is better absorbed here than turned into a failed init.
    // Capped at 2^31 before rounding: the largest power of 2 a uint32_t holds, and
    // anything above it would round to 2^32, which is 0 once cast, or already 0 in
    // a 32-bit size_t.
    constexpr size_t kMaxItemsPerSlot = size_t{1} << 31;
    const size_t clamped = std::clamp<size_t>(requested, 1, kMaxItemsPerSlot);
    return static_cast<uint32_t>(std::min(round_up_to_power_of_2(clamped), string_buffer_size));
}

inline void Logger::create_local_queues(size_t log_queue_size, size_t string_buffer_size,
                                        size_t string_items_per_slot) {
    log_queue_ = std::make_unique<slick::queue<LogEntry, logger_queue_traits>>(static_cast<uint32_t>(log_queue_size));
    string_queue_ = std::make_unique<slick::queue<char, logger_queue_traits>>(
        static_cast<uint32_t>(string_buffer_size),
        normalize_items_per_slot(string_items_per_slot, string_buffer_size));
}

} // namespace slick::logger

// Macros for easy logging
#if SLICK_LOGGER_ENABLE_SOURCE_LOCATION
#define SLICK_LOGGER_LOG_AT_CALL_SITE(logger_instance, level, ...) \
    do { \
        static constexpr const char* slick_logger_file_name__ = SLICK_LOGGER_FILE_NAME; \
        (logger_instance).log_with_static_location( \
            level, \
            slick::logger::Logger::static_source_location(slick_logger_file_name__), \
            __LINE__, __VA_ARGS__); \
    } while (false)
#else
#define SLICK_LOGGER_LOG_AT_CALL_SITE(logger_instance, level, ...) \
    (logger_instance).log(level, __VA_ARGS__)
#endif

#define SLICK_LOGGER_LOG_IF_ENABLED(level, ...)                  \
    do {                                                         \
        auto& slick_logger_instance__ = slick::logger::Logger::instance(); \
        if (slick_logger_instance__.should_log(level)) {         \
            SLICK_LOGGER_LOG_AT_CALL_SITE(slick_logger_instance__, level, __VA_ARGS__); \
        }                                                        \
    } while (false)

#define LOG_TRACE(...) SLICK_LOGGER_LOG_IF_ENABLED(slick::logger::LogLevel::L_TRACE, __VA_ARGS__)
#define LOG_DEBUG(...) SLICK_LOGGER_LOG_IF_ENABLED(slick::logger::LogLevel::L_DEBUG, __VA_ARGS__)
#define LOG_INFO(...) SLICK_LOGGER_LOG_IF_ENABLED(slick::logger::LogLevel::L_INFO, __VA_ARGS__)
#define LOG_WARN(...) SLICK_LOGGER_LOG_IF_ENABLED(slick::logger::LogLevel::L_WARN, __VA_ARGS__)
#define LOG_ERROR(...) SLICK_LOGGER_LOG_IF_ENABLED(slick::logger::LogLevel::L_ERROR, __VA_ARGS__)
#define LOG_FATAL(...) SLICK_LOGGER_LOG_IF_ENABLED(slick::logger::LogLevel::L_FATAL, __VA_ARGS__)

// ---- Sink-targeted logging ----
//
// LOG_SINK_<LEVEL>(sink, ...) routes to one sink and, unlike sink->log_<level>(...),
// checks both the sink's own minimum level and the global level before the
// arguments appear in the expansion, so a filtered-out call evaluates nothing.
// It also attaches the call site, which the direct sink helpers cannot.
//
// `sink` may be an ISink reference, a raw pointer, or a smart pointer, and is
// evaluated exactly once.

#if SLICK_LOGGER_ENABLE_SOURCE_LOCATION
#define SLICK_LOGGER_LOG_TO_SINK_AT_CALL_SITE(logger_instance, sink_index, level, ...) \
    do { \
        static constexpr const char* slick_logger_file_name__ = SLICK_LOGGER_FILE_NAME; \
        (logger_instance).log_to_sink_with_static_location( \
            sink_index, \
            level, \
            slick::logger::Logger::static_source_location(slick_logger_file_name__), \
            __LINE__, __VA_ARGS__); \
    } while (false)
#else
#define SLICK_LOGGER_LOG_TO_SINK_AT_CALL_SITE(logger_instance, sink_index, level, ...) \
    (logger_instance).log_to_sink(sink_index, level, __VA_ARGS__)
#endif

#define SLICK_LOGGER_LOG_TO_SINK_IF_ENABLED(sink, level, ...)            \
    do {                                                                 \
        auto* slick_logger_sink__ = slick::logger::detail::sink_ptr(sink); \
        auto& slick_logger_instance__ = slick::logger::Logger::instance(); \
        if (slick_logger_sink__ && slick_logger_sink__->should_log(slick_logger_instance__, level)) { \
            SLICK_LOGGER_LOG_TO_SINK_AT_CALL_SITE(slick_logger_instance__, \
                slick_logger_sink__->index(), level, __VA_ARGS__);       \
        }                                                                \
    } while (false)

#define LOG_SINK_TRACE(sink, ...) SLICK_LOGGER_LOG_TO_SINK_IF_ENABLED(sink, slick::logger::LogLevel::L_TRACE, __VA_ARGS__)
#define LOG_SINK_DEBUG(sink, ...) SLICK_LOGGER_LOG_TO_SINK_IF_ENABLED(sink, slick::logger::LogLevel::L_DEBUG, __VA_ARGS__)
#define LOG_SINK_INFO(sink, ...) SLICK_LOGGER_LOG_TO_SINK_IF_ENABLED(sink, slick::logger::LogLevel::L_INFO, __VA_ARGS__)
#define LOG_SINK_WARN(sink, ...) SLICK_LOGGER_LOG_TO_SINK_IF_ENABLED(sink, slick::logger::LogLevel::L_WARN, __VA_ARGS__)
#define LOG_SINK_ERROR(sink, ...) SLICK_LOGGER_LOG_TO_SINK_IF_ENABLED(sink, slick::logger::LogLevel::L_ERROR, __VA_ARGS__)
#define LOG_SINK_FATAL(sink, ...) SLICK_LOGGER_LOG_TO_SINK_IF_ENABLED(sink, slick::logger::LogLevel::L_FATAL, __VA_ARGS__)
