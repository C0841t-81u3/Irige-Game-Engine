#include "scripting/native_library_loader.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <process.h>
#else
#  include <dlfcn.h>
#  include <unistd.h>
#endif

namespace irige::scripting::detail {

namespace {

const char* platform_lib_prefix() noexcept {
#if defined(_WIN32)
    return "";
#else
    return "lib";
#endif
}

const char* platform_lib_ext() noexcept {
#if defined(_WIN32)
    return ".dll";
#elif defined(__APPLE__)
    return ".dylib";
#else
    return ".so";
#endif
}

}  // namespace

void copy_str(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

std::uint64_t current_pid() noexcept {
#if defined(_WIN32)
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

void* open_shared_lib(const std::filesystem::path& path, char* err_buf, std::size_t err_cap) noexcept {
#if defined(_WIN32)
    HMODULE mod = LoadLibraryW(path.wstring().c_str());
    if (!mod) {
        const DWORD err = GetLastError();
        std::snprintf(err_buf, err_cap, "LoadLibraryW failed (Win32 error %lu)", static_cast<unsigned long>(err));
    }
    return static_cast<void*>(mod);
#else
    (void)dlerror();
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char* msg = dlerror();
        copy_str(err_buf, err_cap, msg ? msg : "dlopen failed");
    }
    return handle;
#endif
}

void close_shared_lib(void* handle) noexcept {
    if (!handle) {
        return;
    }
#if defined(_WIN32)
    FreeLibrary(static_cast<HMODULE>(handle));
#else
    dlclose(handle);
#endif
}

IrigeScriptEntryFn lookup_entry_fn(
    void* handle,
    const char* symbol,
    char* err_buf,
    std::size_t err_cap) noexcept {
    if (!handle) {
        return nullptr;
    }
#if defined(_WIN32)
    FARPROC proc = GetProcAddress(static_cast<HMODULE>(handle), symbol);
    if (!proc) {
        const DWORD err = GetLastError();
        std::snprintf(err_buf, err_cap, "Missing symbol '%s' (Win32 error %lu)", symbol, static_cast<unsigned long>(err));
        return nullptr;
    }
    IrigeScriptEntryFn fn = nullptr;
    static_assert(sizeof(fn) == sizeof(proc));
    std::memcpy(&fn, &proc, sizeof(fn));
    return fn;
#else
    (void)dlerror();
    void* sym = dlsym(handle, symbol);
    const char* err = dlerror();
    if (err || !sym) {
        copy_str(err_buf, err_cap, err ? err : "Missing entry symbol");
        return nullptr;
    }
    IrigeScriptEntryFn fn = nullptr;
    static_assert(sizeof(fn) == sizeof(sym));
    std::memcpy(&fn, &sym, sizeof(fn));
    return fn;
#endif
}

bool resolve_library_file(
    std::string_view raw_path,
    const std::filesystem::path& base_dir,
    std::filesystem::path& out_path) {
    if (raw_path.empty()) {
        return false;
    }

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path input(raw_path);

    auto try_candidate = [&](const fs::path& candidate) -> bool {
        if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
            out_path = candidate;
            return true;
        }
        return false;
    };

    if (try_candidate(input)) {
        return true;
    }
    if (!base_dir.empty() && input.is_relative() && try_candidate(base_dir / input)) {
        return true;
    }

    if (!input.has_extension()) {
        const fs::path parent = input.parent_path();
        const std::string stem = input.filename().string();

        const fs::path decorated = parent / (std::string(platform_lib_prefix()) + stem + platform_lib_ext());
        if (try_candidate(decorated)) {
            return true;
        }
        if (!base_dir.empty() && decorated.is_relative() && try_candidate(base_dir / decorated)) {
            return true;
        }

        const fs::path plain_ext = parent / (stem + platform_lib_ext());
        if (try_candidate(plain_ext)) {
            return true;
        }
        if (!base_dir.empty() && plain_ext.is_relative() && try_candidate(base_dir / plain_ext)) {
            return true;
        }

#if defined(_WIN32)
        const fs::path mingw_ext = parent / (std::string("lib") + stem + platform_lib_ext());
        if (try_candidate(mingw_ext)) {
            return true;
        }
        if (!base_dir.empty() && mingw_ext.is_relative() && try_candidate(base_dir / mingw_ext)) {
            return true;
        }
#endif
    }

    return false;
}

}  // namespace irige::scripting::detail
