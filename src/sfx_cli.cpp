#include "nz_sfx/sfx_cli.hpp"
#include <vector>
#include <string>
#include <cstdlib>
#include <cstdio>
#include <thread>
#include <chrono>
#include <cstring>
#include <fstream>
#include <x86intrin.h>
#include <cpuid.h>
#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/time.h>
#endif
#include <cstdint>
#include <ctime>

#include <algorithm>
#include <cctype>

namespace nz {
namespace recon {

namespace {

bool StartsWith(const std::string& value, const std::string& prefix) {
    return value.size() >= prefix.size() &&
           std::equal(prefix.begin(), prefix.end(), value.begin());
}

Command ParseCommand(const std::string& token) {
    if (token == "a") {
        return Command::kAdd;
    }
    if (token == "l") {
        return Command::kList;
    }
    if (token == "t") {
        return Command::kTest;
    }
    if (token == "s") {
        return Command::kSimulate;
    }
    if (token == "x") {
        return Command::kExtract;
    }
    if (token == "w32c") {
        return Command::kW32c;
    }
    if (token == "info") {
        return Command::kInfo;
    }
    if (token == "help") {
        return Command::kHelp;
    }
    return Command::kUnknown;
}

Compressor ParseCompressor(const std::string& value, bool* ok) {
    if (ok != nullptr) {
        *ok = true;
    }
    if (value == "n") {
        return Compressor::kNone;
    }
    if (value == "f") {
        return Compressor::kLzpf;
    }
    if (value == "F") {
        return Compressor::kLzpfLarge;
    }
    if (value == "d") {
        return Compressor::kLzhd;
    }
    if (value == "dp") {
        return Compressor::kLzhdParallel;
    }
    if (value == "dP") {
        return Compressor::kLzhdParallelExtra;
    }
    if (value == "D") {
        return Compressor::kLzhds;
    }
    if (value == "Dp") {
        return Compressor::kLzhdsParallel;
    }
    if (value == "DP") {
        return Compressor::kLzhdsParallelExtra;
    }
    if (value == "o") {
        return Compressor::kOptimum1;
    }
    if (value == "O") {
        return Compressor::kOptimum2;
    }
    if (value == "c") {
        return Compressor::kCm;
    }
    if (ok != nullptr) {
        *ok = false;
    }
    return Compressor::kOptimum1;
}

}  // namespace

CliOptions ParseCli(int argc, char** argv) {
    CliOptions out;
    if (argv == nullptr || argc <= 1) {
        out.show_usage = true;
        return out;
    }

    for (int i = 1; i < argc; ++i) {
        if (argv[i] != nullptr) {
            out.passthrough_args.emplace_back(argv[i]);
        }
    }

    out.command_token = argv[1] == nullptr ? "" : argv[1];
    out.command = ParseCommand(out.command_token);
    if (out.command == Command::kUnknown) {
        out.show_usage = true;
        out.unknown_command = out.command_token;
        return out;
    }

    if (out.command == Command::kHelp) {
        out.show_advanced_help = true;
        return out;
    }
    if (out.command == Command::kInfo) {
        return out;
    }

    // The original scans EVERY argument after the command for switches -- a "-y"
    // after the archive name is still a switch (measured: `x arc -y` overwrites,
    // `x arc -v -y` shows the -v header). Values must be attached (`-o out` makes
    // "out" the archive; `-x` alone is "Unknown argument: -x"), and a lone "-" is
    // rejected the same way on the decode commands. The first switch it cannot
    // parse stops the run with "Unknown argument: <switch>".
    std::vector<std::string> plain;
    for (int i = 2; i < argc; ++i) {
        const char* raw = argv[i];
        if (raw == nullptr) continue;
        const std::string token(raw);
        if (token.empty() || token[0] != '-') { plain.push_back(token); continue; }
        const std::string sw = token.substr(1);
        const auto is_digits = [](const std::string& v) {
            return std::all_of(v.begin(), v.end(), [](unsigned char ch) { return std::isdigit(ch) != 0; });
        };
        // Decimal digits, wrapping at 64 bits as the original does (std::stoull
        // threw out of main on twenty digits).
        const auto wrap_u64 = [](const std::string& v) {
            std::uint64_t n = 0;
            for (const char ch : v) n = n * 10u + static_cast<std::uint64_t>(ch - '0');
            return n;
        };
        // <n>[k,m,g] with an optional decimal part ("-m1.5g" is accepted).
        const auto parse_size = [&](const std::string& v, std::uint64_t* out_bytes) {
            if (v.empty()) { *out_bytes = 0; return true; }
            std::string num = v; std::uint64_t unit = 1;
            const char last = num.back();
            if (last == 'k' || last == 'm' || last == 'g') {
                unit = (last == 'k') ? 1024ull : (last == 'm') ? 1048576ull : 1073741824ull;
                num.pop_back();
            }
            if (num.empty()) return false;
            const std::size_t dot = num.find('.');
            const std::string ip = (dot == std::string::npos) ? num : num.substr(0, dot);
            const std::string fp = (dot == std::string::npos) ? "" : num.substr(dot + 1);
            if (!is_digits(ip) || !is_digits(fp) || (ip.empty() && fp.empty())) return false;
            *out_bytes = wrap_u64(ip) * unit;
            if (!fp.empty()) *out_bytes += static_cast<std::uint64_t>(std::stod("0." + fp) * static_cast<double>(unit));
            return true;
        };
        bool ok = true;
        if (sw.empty())                 ok = false;
        else if (sw == "r")             out.recurse = true;
        else if (sw == "y")             out.yes_to_all = true;
        else if (sw == "v")             out.verbose = true;
        else if (sw == "sp")            out.strip_paths = true;
        else if (sw == "nt")            out.no_timestamps = true;
        else if (sw == "np")            out.no_permissions = true;
        else if (sw == "nm")            { out.no_timestamps = true; out.no_permissions = true; out.checksum = ChecksumMode::kNone; }
        else if (sw == "nofilenameext") out.no_filename_ext = true;
        else if (sw == "swapinout")     out.swapinout = true;
        else if (sw == "forceout")      out.forceout = true;
        else if (sw == "fo")            out.restore_ownership = true;
        else if (sw == "pause")         out.pause = true;
        else if (sw == "continue")      { /* accepted silently by the original */ }
        else if (sw == "forcemem")      out.deprecated_forcemem = true;
        else if (sw[0] == 'c') {
            bool cok = false;
            out.compressor = ParseCompressor(sw.substr(1), &cok);
            ok = cok;
        } else if (sw[0] == 'h') {
            const std::string v = sw.substr(1);
            if (v == "n") out.checksum = ChecksumMode::kNone;
            else if (v == "c") out.checksum = ChecksumMode::kCrc16;
            else if (v == "C") out.checksum = ChecksumMode::kCrc32;
            else if (v == "f") out.checksum = ChecksumMode::kFletcher16;
            else ok = false;
        } else if (sw[0] == 's') {
            const std::string v = sw.substr(1);
            ok = (v == "n" || v == "e" || v == "a" || v == "s");
            if (ok) out.sort_mode = (v == "n") ? 0u : (v == "e") ? 1u : (v == "a") ? 2u : 3u;
        } else if (sw[0] == 'o') {
            out.output_path = sw.substr(1);            // may be empty: no effect
        } else if (sw[0] == 'x') {
            if (sw.size() < 2u) ok = false; else out.exclude_patterns.push_back(sw.substr(1));
        } else if (sw.compare(0, 2, "br") == 0) {
            ok = parse_size(sw.substr(2), &out.read_buffer_bytes);
            if (ok) { out.read_buffer_set = true; out.read_buffer_bytes &= 0xffffffffull; }   // 32 bits (measured: -br5g is 1024 MB)
        } else if (sw.compare(0, 2, "bw") == 0) {
            ok = parse_size(sw.substr(2), &out.write_buffer_bytes);
            if (ok) { out.write_buffer_set = true; out.write_buffer_bytes &= 0xffffffffull; }
        } else if (sw[0] == 't') {
            const std::string v = sw.substr(1);
            if (!is_digits(v)) ok = false;
            else out.threads = static_cast<unsigned>(wrap_u64(v));
        } else if (sw[0] == 'p') {
            ok = is_digits(sw.substr(1));
            if (ok && sw.size() > 1u) {
                const std::uint64_t n = wrap_u64(sw.substr(1));
                out.workers = static_cast<unsigned>(n);
                out.workers_over_limit = n > 16u;   // 64-bit test, 32-bit report: "Forced: -p1 => -p16" for 2^32 + 1
            }
        } else if (sw[0] == 'm') {
            ok = parse_size(sw.substr(1), &out.memory_bytes);
        } else ok = false;
        if (!ok) { out.unknown_switches.push_back(token); return out; }
    }

    // `s` (simulate) takes NO archive name: every plain argument is an input
    // file and the archive line reads a fixed placeholder. Measured --
    // `nz s x.nz t.txt` answers "No files found with x.nz" and then compresses
    // t.txt, so x.nz was read as a FILE, and the banner says `Archive:
    // <dummy>.nz` either way.
    if (out.command == Command::kSimulate) {
        out.archive_path = "<dummy>.nz";
        out.positional = plain;
        if (out.positional.empty()) out.positional.push_back("*");
        return out;
    }

    if (plain.empty()) {
        out.show_usage = true;
        out.error = "archive name missing";
        return out;
    }
    out.archive_path = plain.front();
    plain.erase(plain.begin());
    out.positional = plain;
    // -swapinout: the archive name and the first file argument change places (with
    // "*" standing in for a missing file argument -- measured "Archive: *.nz").
    if (out.swapinout) {
        std::string first = out.positional.empty() ? std::string("*") : out.positional.front();
        if (out.positional.empty()) out.positional.push_back(out.archive_path); else out.positional.front() = out.archive_path;
        out.archive_path = first;
    }
    // The original appends ".nz" to whatever archive name it is given unless the
    // name already ends in ".nz" or ".exe" (a self-extractor), case-sensitively
    // (measured: m.bin -> m.bin.nz, m.NZ -> m.NZ.nz, m.EXE -> m.EXE.nz, m.exe and
    // m.tar.nz untouched), or -nofilenameext is set. Same rule for every command.
    if (!out.no_filename_ext) {
        const std::string& a = out.archive_path;
        const auto ends = [&a](const char* suf) {
            const std::size_t n = std::strlen(suf);
            return a.size() >= n && a.compare(a.size() - n, n, suf) == 0;
        };
        // `w32c` appends `.exe`, every other command `.nz` -- measured:
        // `w32c noext` -> `noext.exe`, while `w32c x.nz` keeps `x.nz`.
        if (!ends(".nz") && !ends(".exe"))
            out.archive_path += (out.command == Command::kW32c) ? ".exe" : ".nz";
    }

    // No file arguments: the original scans "*" (measured: `nz a new.nz` in a
    // directory holding one file archives that file; `nz w32c s.exe` does the same).
    if ((out.command == Command::kAdd || out.command == Command::kW32c || out.command == Command::kSimulate) &&
        out.positional.empty()) {
        out.positional.push_back("*");
    }

    return out;
}

std::string FormatGrouped(std::uint64_t value) {
    std::string digits = std::to_string(value);
    std::string out;
    const std::size_t n = digits.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (i != 0 && ((n - i) % 3u) == 0u) out.push_back(' ');
        out.push_back(digits[i]);
    }
    return out;
}

std::string FormatSizeColumn(std::uint64_t bytes) {
    // Unit steps up once the value exceeds NINE of the current unit, and the
    // printed number is rounded rather than truncated. Both measured against the
    // original -- see the header comment for the boundary samples.
    static const char* kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    std::uint64_t unit = 1;
    int idx = 0;
    while (idx < 4 && bytes > 9u * unit * 1024u) { unit *= 1024u; ++idx; }
    const std::uint64_t shown = (idx == 0) ? bytes : (bytes + unit / 2u) / unit;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%6llu %-2s",
                  static_cast<unsigned long long>(shown), kUnits[idx]);
    return std::string(buf);
}

void ClearStatusLine(std::ostream& os) {
    os << '\r' << std::string(79, ' ') << '\r';
}

namespace {

std::string ProcField(const char* path, const char* key) {
    std::ifstream in(path);
    std::string line;
    const std::size_t klen = std::strlen(key);
    while (std::getline(in, line)) {
        if (line.compare(0, klen, key) != 0) continue;
        std::size_t colon = line.find(':');
        if (colon == std::string::npos) return std::string();
        std::size_t b = line.find_first_not_of(" \t", colon + 1);
        if (b == std::string::npos) return std::string();
        std::size_t e = line.find_last_not_of(" \t");
        return line.substr(b, e - b + 1);
    }
    return std::string();
}

// The clock the banner prints, measured the way the original measures it
// (linux32 nz 0x80af0e4..0x80af1a7; the Win64 build's equivalent read from
// fcorbelli's nzfra): wait for the system clock's "millisecond" to change (at
// most 0xffff reads), read the TSC, wait for the next change (again at most
// 0xffff reads), then cycles / (elapsed * 1000 + 1), kept in 16 BITS.
//  - Linux: gettimeofday as a real system call, its "millisecond" being
//    (tv_sec << 10) + (tv_usec >> 10) -- 1.024 ms, which is why a 2.60 GHz part
//    reads about 2653 here, not 2600.
//  - Windows: GetSystemTimeAsFileTime in true milliseconds. It moves in ~15.6 ms
//    steps, so on a fast machine 0xffff reads can end before it moves: the
//    divisor is then 1 and the 16-bit result is any number at all -- the
//    original's "random MHz", reproduced.
unsigned MeasuredMhz(const std::string& cpuinfo_mhz) {
#if defined(__i386__) || defined(__x86_64__)
    (void)cpuinfo_mhz;
#if defined(_WIN32)
    const auto now_ms = []() -> std::uint32_t {
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        const std::uint64_t t = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
        return static_cast<std::uint32_t>((t - 116444736000000000ull) / 10000u);
    };
#else
    const auto now_ms = []() -> std::uint32_t {
        struct timeval tv;
        ::syscall(SYS_gettimeofday, &tv, nullptr);
        return (static_cast<std::uint32_t>(tv.tv_sec) << 10) + (static_cast<std::uint32_t>(tv.tv_usec) >> 10);
    };
#endif
    std::uint32_t a = now_ms(), b = a;
    for (unsigned n = 0xffffu; n != 0u; --n) { b = now_ms(); if (b != a) break; }
    const unsigned long long c0 = __rdtsc();
    std::uint32_t e = b;
    bool moved = false;
    for (unsigned n = 0xffffu; n != 0u; --n) { e = now_ms(); if (e != b) { moved = true; break; } }
    const unsigned long long cycles = __rdtsc() - c0;
    const unsigned long long div = moved ? static_cast<unsigned long long>((e - b) * 1000u + 1u) : 1ull;
    return static_cast<std::uint16_t>(cycles / div);
#else
    return cpuinfo_mhz.empty() ? 0u : (unsigned)std::strtod(cpuinfo_mhz.c_str(), nullptr);
#endif
}

// The brand string from CPUID leaves 0x80000002-4 -- what the original prints,
// on every platform (Windows has no /proc; Linux may hide /proc/cpuinfo).
std::string CpuidBrand() {
    unsigned regs[4] = {0, 0, 0, 0};
    if (!__get_cpuid(0x80000000u, &regs[0], &regs[1], &regs[2], &regs[3]) ||
        regs[0] < 0x80000004u) {
        return std::string();
    }
    char brand[49];
    brand[48] = '\0';
    for (unsigned leaf = 0; leaf < 3u; ++leaf) {
        if (!__get_cpuid(0x80000002u + leaf, &regs[0], &regs[1], &regs[2], &regs[3])) {
            return std::string();
        }
        std::memcpy(brand + leaf * 16u, regs, 16u);
    }
    std::string out(brand);
    // CPUID pads the brand string with leading blanks on many parts.
    const std::size_t first = out.find_first_not_of(' ');
    if (first == std::string::npos) return std::string();
    return out.substr(first, out.find_last_not_of(' ') - first + 1u);
}

#if defined(_WIN32)

// Physical cores and logical processors, so the "+HT" suffix means the same
// thing it does on the Linux build.
void WinCoreCounts(unsigned* physical, unsigned* logical) {
    *physical = 0u;
    *logical = 0u;
    DWORD len = 0;
    GetLogicalProcessorInformation(nullptr, &len);
    if (len != 0u) {
        std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info(
            len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
        if (GetLogicalProcessorInformation(info.data(), &len)) {
            for (const auto& e : info) {
                if (e.Relationship != RelationProcessorCore) continue;
                ++(*physical);
                ULONG_PTR mask = e.ProcessorMask;
                while (mask) { *logical += static_cast<unsigned>(mask & 1u); mask >>= 1; }
            }
        }
    }
    if (*logical == 0u) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        *logical = static_cast<unsigned>(si.dwNumberOfProcessors);
    }
    if (*physical == 0u) *physical = *logical;
    if (*logical == 0u) { *logical = 1u; *physical = 1u; }
}
#endif  // _WIN32

// The hyper-threading ratio the CPU reports for itself: logical processors per
// package over cores per package. Taken from CPUID and not from the OS, because
// the OS can be wrong about it -- under wine GetLogicalProcessorInformation
// describes this 32-core/64-thread host as 32 cores of one thread each -- and
// the original's figures follow the CPU. 1 when there is no SMT.
unsigned SmtRatio() {
    unsigned ratio = 1u;
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (__get_cpuid(1u, &a, &b, &c, &d)) {
        const unsigned logical_per_pkg = (b >> 16u) & 0xffu;
        unsigned cores_per_pkg = 0;
        unsigned a4 = 0, b4 = 0, c4 = 0, d4 = 0;
        if (__get_cpuid_count(4u, 0u, &a4, &b4, &c4, &d4)) cores_per_pkg = ((a4 >> 26u) & 0x3fu) + 1u;
        if (logical_per_pkg > 0u && cores_per_pkg > 0u && logical_per_pkg > cores_per_pkg)
            ratio = logical_per_pkg / cores_per_pkg;
        else if ((d & (1u << 28)) != 0u && logical_per_pkg > 1u && cores_per_pkg == 0u)
            ratio = 2u;   // hyper-threading advertised, core count unavailable
    }
    return ratio == 0u ? 1u : ratio;
}

}  // namespace

void CheckOptionsAndWarn(CliOptions* options, std::ostream& os) {
    // Measured, in this order: the cap on the compressor count, the p/P variants
    // with more than one compressor, more compressors than threads (all three on
    // l, t and x too), and ten or more input names (a, s and w32c).
    constexpr unsigned kMaxCompressors = 16u;
    if (options->workers_over_limit) {
        os << "Warning: unusual number of compressors set!\n"
           << "Forced: -p" << options->workers << " => -p" << kMaxCompressors << '\n';
        options->workers = kMaxCompressors;
    }
    if (options->workers > 1u) {
        const Compressor c = options->compressor;
        if (c == Compressor::kLzhdParallel || c == Compressor::kLzhdParallelExtra ||
            c == Compressor::kLzhdsParallel || c == Compressor::kLzhdsParallelExtra)
            os << "Warning: running multiple parallel compressors simultaneously is inefficient!\n";
        unsigned threads = HostThreadCount();
        if (options->threads > 0u && options->threads < threads) threads = options->threads;
        if (options->workers > threads)
            os << "Warning: number of compressors set is higher than the number of threads!\n";
    }
    const bool writes = options->command == Command::kAdd || options->command == Command::kSimulate ||
                        options->command == Command::kW32c;
    if (writes && options->positional.size() >= 10u)
        os << "Warning: many files passed as arguments. Did you use /dir/*?\n"
              "Prefer '/dir/*' instead, otherwise this may be very slow.\n";
}

unsigned HostThreadCount() {
#if defined(_WIN32)
    // The original says `Threads: 16` on this 32-core/64-thread host, on Linux
    // AND under wine. Logical processors divided by the SMT ratio, which is what
    // the Linux path derives from `siblings` and `cpu cores` -- and the cap
    // comes FIRST here: this host has 64 logical processors and the original
    // says `Threads: 16`, i.e. 32 (a 32-entry affinity mask) halved.
    unsigned physical = 0, logical = 0;
    WinCoreCounts(&physical, &logical);
    if (logical == 0u) logical = 1u;
    if (logical > 32u) logical = 32u;
    const unsigned ratio = SmtRatio();
    if (ratio > 1u && logical / ratio >= 1u) logical /= ratio;
    return logical;
#else
    unsigned logical = 0;
    std::ifstream in("/proc/cpuinfo");
    std::string line;
    while (std::getline(in, line))
        if (line.compare(0, 9, "processor") == 0) ++logical;
    if (logical == 0) logical = 1;
    if (logical > 32u) logical = 32u;
    // The original reports 16 on this host, whose visible count is 32 with
    // hyper-threading -- i.e. it uses PHYSICAL cores, not logical ones.
    const std::string siblings = ProcField("/proc/cpuinfo", "siblings");
    const std::string cores    = ProcField("/proc/cpuinfo", "cpu cores");
    if (!siblings.empty() && !cores.empty() && siblings != cores && logical > 1u) logical /= 2u;
    return logical;
#endif
}

std::string HostSummaryLine() {
    // "<model>|<MHz> MHz|#<cores>[+HT]|<available>/<total> MB", the second line
    // the original prints under its banner and the only line `info` shares with it.
#if defined(_WIN32)
    // `#<cores>[+HT]` is the count of PHYSICAL cores, and it is NOT capped the
    // way `Threads:` is: the original prints `#8+HT` on an 8-core/16-thread
    // E5-2665 (a user's paste of its Windows build) and `#32+HT` on this
    // 32-core/64-thread host (its Windows build under wine, and its Linux build
    // natively). This printed the LOGICAL count, so every hyper-threaded machine
    // saw twice the right number.
    //
    // The count comes from GetSystemInfo and the ratio from CPUID, because the
    // OS's per-core topology can be wrong where the total is not: under wine
    // GetLogicalProcessorInformation describes this host as 32 cores of one
    // thread each while GetSystemInfo still says 64.
    unsigned physical = 0, logical_w = 0;
    WinCoreCounts(&physical, &logical_w);
    SYSTEM_INFO si_banner;
    GetSystemInfo(&si_banner);
    unsigned logical_total = static_cast<unsigned>(si_banner.dwNumberOfProcessors);
    if (logical_total < logical_w) logical_total = logical_w;
    if (logical_total == 0u) logical_total = 1u;
    const unsigned ratio_w = SmtRatio();
    unsigned cores_w = logical_total;
    bool ht_w = false;
    if (ratio_w > 1u && logical_total >= ratio_w) {
        cores_w = logical_total / ratio_w;
        ht_w = true;
    } else if (physical > 0u && logical_w > physical) {
        // hyper-threading the CPU did not describe, but the OS did
        cores_w = physical;
        ht_w = true;
    }
    if (cores_w == 0u) cores_w = 1u;
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    unsigned long long avail_mb = 0, total_mb = 0;
    if (GlobalMemoryStatusEx(&ms)) {
        avail_mb = ms.ullAvailPhys / (1024ull * 1024ull);
        total_mb = ms.ullTotalPhys / (1024ull * 1024ull);
        // The original's 32-bit Windows build reads GlobalMemoryStatus, whose
        // DWORD fields saturate at 4 GB on a machine with more than that, and
        // prints the saturated pair rounded up: a 64 GB desktop shows
        // `4096/4096 MB` (a user's paste of the original, i9-11900K, Windows 11).
        // This build's x86 .exe printed the real figures (`6476/8172 MB` on an
        // 8 GB machine). Match the saturation, in 32-bit builds only.
        if (sizeof(void*) == 4u) {
            if (ms.ullAvailPhys > 0xffffffffull) avail_mb = 4096ull;
            if (ms.ullTotalPhys > 0xffffffffull) total_mb = 4096ull;
        }
    }
    const std::string brand = CpuidBrand();
    char wbuf[512];
    std::snprintf(wbuf, sizeof(wbuf), "%s|%u MHz|#%u%s|%llu/%llu MB",
                  brand.empty() ? "unknown CPU" : brand.c_str(),
                  MeasuredMhz(std::string()),
                  cores_w, ht_w ? "+HT" : "",
                  avail_mb, total_mb);
    return std::string(wbuf);
#else
    const std::string model = ProcField("/proc/cpuinfo", "model name");
    const std::string mhz = ProcField("/proc/cpuinfo", "cpu MHz");
    const std::string siblings = ProcField("/proc/cpuinfo", "siblings");
    const std::string cores = ProcField("/proc/cpuinfo", "cpu cores");

    unsigned logical = 0;
    double max_mhz = 0.0;
    {
        std::ifstream in("/proc/cpuinfo");
        std::string line;
        while (std::getline(in, line)) {
            if (line.compare(0, 9, "processor") == 0) ++logical;
            if (line.compare(0, 7, "cpu MHz") == 0) {
                const std::size_t c = line.find(':');
                if (c != std::string::npos)
                    max_mhz = std::max(max_mhz, std::strtod(line.c_str() + c + 1, nullptr));
            }
        }
    }
    // The CPU count comes from the kernel when /proc/cpuinfo is unreadable
    // (measured: the original prints the identical line either way).
    if (logical == 0u) {
        const long n = ::sysconf(_SC_NPROCESSORS_ONLN);
        logical = n > 0 ? static_cast<unsigned>(n) : 1u;
    }
    // PHYSICAL cores: the original prints `#32+HT` on this 32-core/64-thread host
    // and `#8+HT` on an 8-core/16-thread one (a user's paste of its Windows
    // build). Dividing by the SMT ratio is what makes both right; capping the
    // logical count at 32, which is what this did, only happened to give the
    // right answer on a host whose physical count is also 32.
    unsigned ratio = 0u;
    {
        const unsigned long sib = siblings.empty() ? 0ul : std::strtoul(siblings.c_str(), nullptr, 10);
        const unsigned long cor = cores.empty() ? 0ul : std::strtoul(cores.c_str(), nullptr, 10);
        if (cor > 0ul && sib > cor) ratio = static_cast<unsigned>(sib / cor);
    }
    if (ratio == 0u) ratio = SmtRatio();
    if (ratio > 1u && logical >= ratio) logical /= ratio;
    // The original reports a MEASURED clock (its readings drift around 2653-2752 MHz
    // on a 2.60 GHz part), not the "cpu MHz" field -- that field is a live per-core
    // value and reads the idle floor on a quiet core. Measure the invariant TSC over
    // a short interval, which is what lands in the same place.
    (void)max_mhz;
    const bool ht = (ratio > 1u);

    // MemFree, not MemAvailable: measured against the original, which reports
    // 10261 MB on a host whose MemFree is 10507332 kB and MemAvailable 49801188 kB.
    std::uint64_t total_kb = 0, avail_kb = 0;
    {
        const std::string t = ProcField("/proc/meminfo", "MemTotal");
        const std::string a = ProcField("/proc/meminfo", "MemFree");
        if (!t.empty()) total_kb = std::strtoull(t.c_str(), nullptr, 10);
        if (!a.empty()) avail_kb = std::strtoull(a.c_str(), nullptr, 10);
    }

    // The original takes the model from CPUID, not from /proc/cpuinfo (measured:
    // identical line with the file unreadable).
    std::string brand = model;
    const bool ht_flag = ht;
    if (brand.empty()) brand = CpuidBrand();
    char buf[512];
    std::snprintf(buf, sizeof(buf), "%s|%u MHz|#%u%s|%llu/%llu MB",
                  brand.empty() ? "unknown CPU" : brand.c_str(),
                  MeasuredMhz(mhz),
                  logical, ht_flag ? "+HT" : "",
                  static_cast<unsigned long long>((avail_kb + 512u) / 1024u),
                  static_cast<unsigned long long>((total_kb + 512u) / 1024u));
    return std::string(buf);
#endif
}

// The free memory the banner shows (`<free>/<total> MB`): MemFree on Linux,
// rounded to the nearest MB; ullAvailPhys on Windows, saturated at 4096 MB in a
// 32-bit build as the original's GlobalMemoryStatus does. `a` and `s` compare
// the -m budget against it.
std::uint64_t HostFreeMemoryMB() {
#if defined(_WIN32)
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return 0u;
    if (sizeof(void*) == 4u && ms.ullAvailPhys > 0xffffffffull) return 4096u;
    return ms.ullAvailPhys / (1024ull * 1024ull);
#else
    const std::string a = ProcField("/proc/meminfo", "MemFree");
    if (a.empty()) return 0u;
    return (std::strtoull(a.c_str(), nullptr, 10) + 512u) / 1024u;
#endif
}

// The memory a new allocation can still get without pushing anything out:
// MemAvailable on Linux (free pages plus reclaimable cache), ullAvailPhys on
// Windows. 0 when unknown. Decides whether `a` can afford the self-check's
// decoders next to its encoders.
std::uint64_t HostAvailableMemoryMB() {
#if defined(_WIN32)
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return 0u;
    return ms.ullAvailPhys / (1024ull * 1024ull);
#else
    const std::string a = ProcField("/proc/meminfo", "MemAvailable");
    if (a.empty()) return 0u;
    return std::strtoull(a.c_str(), nullptr, 10) / 1024u;
#endif
}

void PrintBanner(std::ostream& os) {
    // Layout matched to the original, which prints the product line and then the
    // host summary with no leading blank. The build tag names the platform the way
    // the original's builds do ("/Linux32" and "/Linux64" are its own strings; the
    // Windows pair follows the same pattern -- the original Windows binary is
    // packed, so its exact tag could not be read and "Win32"/"Win64" is the
    // natural reading). Leading CR and BOTH lines go to stderr in the original --
    // everything else it prints goes to stdout, so piping stdout gives you just
    // the data. Measured by capturing the two streams separately.
#if defined(_WIN32)
    const char* tag = (sizeof(void*) == 8) ? "Win64" : "Win32";
#else
    const char* tag = (sizeof(void*) == 8) ? "Linux64" : "Linux32";
#endif
    // The original emits the whole thing in one write(2) -- the CR, the product
    // line, its newline and the host summary with no trailing newline -- then a
    // separate write of the closing "\n" (measured: a 145-byte write followed by a
    // 1-byte write on stderr). std::cerr is unit-buffered, so each `<<` would be
    // its own syscall; build the block and write it once to match.
    std::string block = "\rNanoZip 0.09 alpha/";
    block += tag;
    block += "  (C) 2008-2011 Sami Runsas  www.nanozip.net\n";
    block += HostSummaryLine();
    os.write(block.data(), static_cast<std::streamsize>(block.size()));
    os << '\n';
}

void PrintUsage(const char* program_name, std::ostream& os) {
    const char* prog = (program_name != nullptr) ? program_name : "nz-re";
    os << "\nusage: " << prog << " <command> [-<opt_1>...-<opt_n>] <archive_file> <files...>\n";
    os << "e.g. " << prog << " a -cO -m1.2g backup document1.txt document2.txt\n\n";

    os << " commands:\n";
    os << "  a       add files to archive\n";
    os << "  l       list contents of archive\n";
    os << "  t       test archive, decompress without writing output\n";
    os << "  s       simulate compression without writing output\n";
    os << "  x       extract files from archive\n";
    os << "  w32c    create self-extracting archive (windows 32-bit console)\n";
    os << "  info    information about host system\n";
    os << "  help    show advanced options\n\n";

    os << " compression specific options (must be set at compression time):\n";
    os << "  c<n,f,F,         compressor: none, nz_lzpf, nz_lzpf_large,\n";
    os << "    d,dp,dP        nz_lzhd, nz_lzhd_parallel, nz_lzhd_parallel_extra,\n";
    os << "    D,Dp,DP        nz_lzhds, nz_lzhds_parallel, nz_lzhds_parallel_extra,\n";
    os << "    o,O,c>         nz_optimum1 (default), nz_optimum2, nz_cm\n";
    os << "                   (use parallel compressor on multicore platform only)\n";
    os << "  p<0...n>         number of compressors to run in parallel\n";
    os << "                   (default: 0=auto/smart config based on -c, -t and files)\n";
    os << "  m<0...n>[k,m,g]  memory use (approximate limit) (default: 512m)\n";
    os << "  s<n,e,a,s>       sort files before compression by: nothing,\n";
    os << "                   extension (default), name, size\n\n";

    os << " general options:\n";
    os << "  -                stop scanning switches\n";
    os << "  r                recurse subdirectories\n";
    os << "  t<0...n>         number of threads (default: 0=autodetect)\n";
    os << "  br<0...n>[k,m,g] read-ahead buffer size (default: auto)\n";
    os << "  bw<0...n>[k,m,g] write-behind buffer size (default: auto)\n";
    os << "  h<n,c,C,f>       checksum: none, crc16, crc32, fletcher16 (default)\n";
    os << "  nt               do not store timestamps\n";
    os << "  np               do not store permissions\n";
    os << "  nm               do not store metadata or redundancy (equals -nt -np -hn)\n";
    os << "  sp               strip paths from files\n";
    os << "  o<path>          output path\n";
    os << "  y                yes to all queries\n";
    os << "  v                verbose\n";
    os << "  x<file>          exclude file(s)\n";
}

void PrintAdvancedHelp(std::ostream& os) {
    os << "\nThe following options may be useful for people running benchmarks:\n\n";
    os << " -swapinout        swap archive name with source filename\n";
    os << " -forceout         replace filenames inside archive with a source filename\n";
    os << " -nofilenameext    do not add .nz extension to archive filename\n\n";
    os << "Unix specific options:\n\n";
    os << " -fo               re/store file ownership (user & group)\n\n";
    os << "Miscellaneous options:\n\n";
    os << " -pause            pause before quitting\n";
}

const char* CommandToString(Command command) {
    switch (command) {
        case Command::kAdd:
            return "a";
        case Command::kList:
            return "l";
        case Command::kTest:
            return "t";
        case Command::kSimulate:
            return "s";
        case Command::kExtract:
            return "x";
        case Command::kW32c:
            return "w32c";
        case Command::kInfo:
            return "info";
        case Command::kHelp:
            return "help";
        case Command::kUnknown:
        default:
            return "unknown";
    }
}

const char* CompressorToString(Compressor compressor) {
    switch (compressor) {
        case Compressor::kNone:
            return "none";
        case Compressor::kLzpf:
            return "nz_lzpf";
        case Compressor::kLzpfLarge:
            return "nz_lzpf_large";
        case Compressor::kLzhd:
            return "nz_lzhd";
        case Compressor::kLzhdParallel:
            return "nz_lzhd_parallel";
        case Compressor::kLzhdParallelExtra:
            return "nz_lzhd_parallel_extra";
        case Compressor::kLzhds:
            return "nz_lzhds";
        case Compressor::kLzhdsParallel:
            return "nz_lzhds_parallel";
        case Compressor::kLzhdsParallelExtra:
            return "nz_lzhds_parallel_extra";
        case Compressor::kOptimum1:
            return "nz_optimum1";
        case Compressor::kOptimum2:
            return "nz_optimum2";
        case Compressor::kCm:
            return "nz_cm";
        default:
            return "unknown";
    }
}

}  // namespace recon
}  // namespace nz
