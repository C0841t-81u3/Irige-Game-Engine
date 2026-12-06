#include "scripting/native_script_host.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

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

namespace irige::scripting {

namespace {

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

IrigeScriptEntryFn lookup_entry_fn(void* handle, const char* symbol, char* err_buf, std::size_t err_cap) noexcept {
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

const char* script_status_label(ScriptStatus status) noexcept {
    switch (status) {
        case ScriptStatus::Unloaded: return "Unloaded";
        case ScriptStatus::Loaded:   return "Loaded";
        case ScriptStatus::Running:  return "Running";
        case ScriptStatus::Paused:   return "Paused";
        case ScriptStatus::Error:    return "Error";
    }
    return "Unloaded";
}

NativeScriptHost::~NativeScriptHost() {
    shutdown();
}

void NativeScriptHost::init(const IrigeEngineAPI& api, const std::filesystem::path& base_dir) {
    api_ = api;
    base_dir_ = base_dir;

    static std::atomic<std::uint64_t> s_host_counter{0};
    const std::uint64_t host_id = ++s_host_counter;

    std::error_code ec;
    const auto temp_root = std::filesystem::temp_directory_path(ec);
    char folder_name[80];
    std::snprintf(folder_name, sizeof(folder_name), "irige_scripts_%llu_%llu",
                  static_cast<unsigned long long>(current_pid()),
                  static_cast<unsigned long long>(host_id));
    shadow_dir_ = (ec ? std::filesystem::current_path() : temp_root) / folder_name;
    std::filesystem::create_directories(shadow_dir_, ec);
}

void NativeScriptHost::shutdown() noexcept {
    for (auto& slot : slots_) {
        if (slot.node_id != scene::kInvalidNodeId || slot.library_handle != nullptr) {
            release_slot(slot);
            slot = ScriptSlot{};
        }
    }
    if (!shadow_dir_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(shadow_dir_, ec);
    }
}

NativeScriptHost::ScriptSlot* NativeScriptHost::find_slot(scene::NodeId node_id) noexcept {
    if (node_id == scene::kInvalidNodeId) {
        return nullptr;
    }
    for (auto& slot : slots_) {
        if (slot.node_id == node_id) {
            return &slot;
        }
    }
    return nullptr;
}

const NativeScriptHost::ScriptSlot* NativeScriptHost::find_slot(scene::NodeId node_id) const noexcept {
    if (node_id == scene::kInvalidNodeId) {
        return nullptr;
    }
    for (const auto& slot : slots_) {
        if (slot.node_id == node_id) {
            return &slot;
        }
    }
    return nullptr;
}

NativeScriptHost::ScriptSlot* NativeScriptHost::find_or_alloc_slot(scene::NodeId node_id) noexcept {
    if (ScriptSlot* existing = find_slot(node_id)) {
        return existing;
    }
    for (auto& slot : slots_) {
        if (slot.node_id == scene::kInvalidNodeId) {
            slot.node_id = node_id;
            return &slot;
        }
    }
    return nullptr;
}

void NativeScriptHost::emit_log(IrigeLogLevel level, const char* msg) const noexcept {
    if (api_.log && msg) {
        api_.log(api_.ctx, level, msg);
    }
}

bool NativeScriptHost::resolve_library_path(std::string_view raw_path, std::filesystem::path& out_path) const {
    return resolve_library_path(raw_path, base_dir_, out_path);
}

bool NativeScriptHost::resolve_library_path(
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
    if (!base_dir.empty() && input.is_relative()) {
        if (try_candidate(base_dir / input)) {
            return true;
        }
    }

    // Also allow passing extensionless or platform-agnostic stem like "scripts/rust_day_cycle"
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
        // MinGW-built shared libraries may carry a "lib" prefix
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

void NativeScriptHost::release_slot(ScriptSlot& slot) noexcept {
    if (slot.ready_called && slot.vtable && slot.vtable->on_shutdown) {
        slot.vtable->on_shutdown(slot.script_state, &api_, slot.node_id);
    }
    slot.ready_called = false;
    slot.script_state = nullptr;
    slot.vtable = nullptr;

    if (slot.library_handle) {
        close_shared_lib(slot.library_handle);
        slot.library_handle = nullptr;
    }

    if (!slot.shadow_path.empty()) {
        std::error_code ec;
        std::filesystem::remove(slot.shadow_path, ec);
        slot.shadow_path.clear();
    }
}

bool NativeScriptHost::load_slot(
    ScriptSlot& slot,
    std::string_view raw_path,
    bool call_ready,
    ScriptStatus target_status,
    bool node_active) {
    release_slot(slot);
    copy_str(slot.source_path, sizeof(slot.source_path), raw_path);
    slot.script_name[0] = '\0';
    slot.status_detail[0] = '\0';
    slot.node_active = node_active;

    if (raw_path.empty()) {
        slot.status = ScriptStatus::Unloaded;
        return true;
    }

    namespace fs = std::filesystem;
    fs::path resolved;
    if (!resolve_library_path(raw_path, resolved)) {
        slot.status = ScriptStatus::Error;
        copy_str(slot.status_detail, sizeof(slot.status_detail), "Library file not found");
        char log_buf[384];
        std::snprintf(log_buf, sizeof(log_buf), "[Scripting] Library not found: %.*s",
                      static_cast<int>(std::min<std::size_t>(raw_path.size(), 256)), raw_path.data());
        emit_log(IRIGE_LOG_ERROR, log_buf);
        return false;
    }

    std::error_code ec;
    const auto file_size = fs::file_size(resolved, ec);
    if (ec || file_size == 0) {
        slot.status = ScriptStatus::Error;
        copy_str(slot.status_detail, sizeof(slot.status_detail), "Empty or unreadable library file");
        emit_log(IRIGE_LOG_ERROR, "[Scripting] Cannot copy empty or unreadable script library");
        return false;
    }

    if (shadow_dir_.empty()) {
        init(api_, base_dir_);
    }
    fs::create_directories(shadow_dir_, ec);

    const std::uint64_t gen = ++generation_counter_;
    char shadow_name[512];
    std::snprintf(shadow_name, sizeof(shadow_name), "shadow_n%llu_g%llu_%s",
                  static_cast<unsigned long long>(slot.node_id),
                  static_cast<unsigned long long>(gen),
                  resolved.filename().string().c_str());
    const fs::path shadow_path = shadow_dir_ / shadow_name;

    if (!fs::copy_file(resolved, shadow_path, fs::copy_options::overwrite_existing, ec)) {
        slot.status = ScriptStatus::Error;
        copy_str(slot.status_detail, sizeof(slot.status_detail), "Shadow copy failed");
        emit_log(IRIGE_LOG_ERROR, "[Scripting] Failed to create hot-reload shadow copy");
        return false;
    }
    slot.shadow_path = shadow_path;

    char err_buf[256]{};
    void* handle = open_shared_lib(shadow_path, err_buf, sizeof(err_buf));
    if (!handle) {
        slot.status = ScriptStatus::Error;
        copy_str(slot.status_detail, sizeof(slot.status_detail), err_buf);
        fs::remove(shadow_path, ec);
        slot.shadow_path.clear();
        char log_buf[384];
        std::snprintf(log_buf, sizeof(log_buf), "[Scripting] Load error: %s", err_buf);
        emit_log(IRIGE_LOG_ERROR, log_buf);
        return false;
    }

    IrigeScriptEntryFn entry_fn = lookup_entry_fn(handle, IRIGE_SCRIPT_ENTRY_SYMBOL, err_buf, sizeof(err_buf));
    if (!entry_fn) {
        close_shared_lib(handle);
        fs::remove(shadow_path, ec);
        slot.shadow_path.clear();
        slot.status = ScriptStatus::Error;
        copy_str(slot.status_detail, sizeof(slot.status_detail), err_buf);
        char log_buf[384];
        std::snprintf(log_buf, sizeof(log_buf), "[Scripting] Entry lookup error: %s", err_buf);
        emit_log(IRIGE_LOG_ERROR, log_buf);
        return false;
    }

    const IrigeScriptVTable* vtable = entry_fn();
    if (!vtable || vtable->abi_version != IRIGE_SCRIPT_ABI_VERSION) {
        const std::uint32_t got_abi = vtable ? vtable->abi_version : 0u;
        close_shared_lib(handle);
        fs::remove(shadow_path, ec);
        slot.shadow_path.clear();
        slot.status = ScriptStatus::Error;
        std::snprintf(slot.status_detail, sizeof(slot.status_detail), "ABI mismatch (got v%u, expected v%u)",
                      got_abi, IRIGE_SCRIPT_ABI_VERSION);
        emit_log(IRIGE_LOG_ERROR, slot.status_detail);
        return false;
    }

    slot.library_handle = handle;
    slot.vtable = vtable;
    slot.generation = gen;
    copy_str(slot.script_name, sizeof(slot.script_name),
             (vtable->script_name && vtable->script_name[0] != '\0') ? vtable->script_name : resolved.stem().string());

    if (call_ready && node_active) {
        if (vtable->on_ready) {
            slot.script_state = vtable->on_ready(&api_, slot.node_id);
        }
        slot.ready_called = true;
        slot.status = target_status;
    } else {
        slot.status = ScriptStatus::Loaded;
    }

    std::snprintf(slot.status_detail, sizeof(slot.status_detail), "%s (gen #%llu)",
                  slot.script_name, static_cast<unsigned long long>(slot.generation));

    char ok_buf[256];
    std::snprintf(ok_buf, sizeof(ok_buf), "[Scripting] Loaded '%s' (gen #%llu) on node #%llu",
                  slot.script_name,
                  static_cast<unsigned long long>(slot.generation),
                  static_cast<unsigned long long>(slot.node_id));
    emit_log(IRIGE_LOG_INFO, ok_buf);
    return true;
}

bool NativeScriptHost::sync_node(
    scene::NodeId node_id,
    std::string_view raw_path,
    bool enabled,
    bool call_ready,
    bool node_active) {
    if (raw_path.empty() || !enabled) {
        unload_node(node_id);
        return true;
    }
    ScriptSlot* slot = find_or_alloc_slot(node_id);
    if (!slot) {
        emit_log(IRIGE_LOG_ERROR, "[Scripting] Maximum script slot capacity reached");
        return false;
    }
    const ScriptStatus target = (call_ready && node_active) ? ScriptStatus::Running : ScriptStatus::Loaded;
    return load_slot(*slot, raw_path, call_ready, target, node_active);
}

void NativeScriptHost::set_node_active(scene::NodeId node_id, bool active, bool sim_running, bool sim_paused) {
    ScriptSlot* slot = find_slot(node_id);
    if (!slot) {
        return;
    }
    slot->node_active = active;
    if (active && (sim_running || sim_paused) && slot->library_handle && slot->vtable) {
        if (!slot->ready_called) {
            if (slot->vtable->on_ready) {
                slot->script_state = slot->vtable->on_ready(&api_, slot->node_id);
            }
            slot->ready_called = true;
        }
        slot->status = sim_paused ? ScriptStatus::Paused : ScriptStatus::Running;
    }
}

void NativeScriptHost::unload_node(scene::NodeId node_id) noexcept {
    if (ScriptSlot* slot = find_slot(node_id)) {
        release_slot(*slot);
        *slot = ScriptSlot{};
    }
}

void NativeScriptHost::prune_missing_nodes(const scene::Scene& scene) noexcept {
    for (auto& slot : slots_) {
        if (slot.node_id != scene::kInvalidNodeId && scene.find_node(slot.node_id) == nullptr) {
            release_slot(slot);
            slot = ScriptSlot{};
        }
    }
}

bool NativeScriptHost::can_resolve(std::string_view raw_path) const {
    std::filesystem::path resolved;
    return resolve_library_path(raw_path, resolved);
}

void NativeScriptHost::start_all(const scene::Scene& scene) {
    for (const auto& node : scene.nodes()) {
        if (!node.script_enabled || node.script_path[0] == '\0') {
            continue;
        }
        ScriptSlot* slot = find_or_alloc_slot(node.id);
        if (!slot) {
            continue;
        }
        slot->node_active = node.active;
        if (!node.active) {
            continue;
        }
        if (slot->library_handle && slot->vtable && !slot->ready_called) {
            if (slot->vtable->on_ready) {
                slot->script_state = slot->vtable->on_ready(&api_, slot->node_id);
            }
            slot->ready_called = true;
            slot->status = ScriptStatus::Running;
        } else if (!slot->library_handle || std::string_view(slot->source_path) != node.script_path) {
            load_slot(*slot, node.script_path, true, ScriptStatus::Running, node.active);
        } else if (slot->ready_called) {
            slot->status = ScriptStatus::Running;
        }
    }
}

void NativeScriptHost::pause_all() noexcept {
    for (auto& slot : slots_) {
        if (slot.node_id != scene::kInvalidNodeId && slot.status == ScriptStatus::Running) {
            slot.status = ScriptStatus::Paused;
        }
    }
}

void NativeScriptHost::resume_all() noexcept {
    for (auto& slot : slots_) {
        if (slot.node_id != scene::kInvalidNodeId && slot.status == ScriptStatus::Paused) {
            slot.status = ScriptStatus::Running;
        }
    }
}

void NativeScriptHost::stop_all() noexcept {
    for (auto& slot : slots_) {
        if (slot.node_id == scene::kInvalidNodeId) {
            continue;
        }
        if (slot.ready_called && slot.vtable && slot.vtable->on_shutdown) {
            slot.vtable->on_shutdown(slot.script_state, &api_, slot.node_id);
        }
        slot.ready_called = false;
        slot.script_state = nullptr;
        if (slot.library_handle && slot.vtable) {
            slot.status = ScriptStatus::Loaded;
        }
    }
}

void NativeScriptHost::reload_all(const scene::Scene& scene, bool sim_running, bool sim_paused) {
    // Unload slots belonging to removed or detached nodes
    for (auto& slot : slots_) {
        if (slot.node_id == scene::kInvalidNodeId) {
            continue;
        }
        const scene::SceneNode* node = scene.find_node(slot.node_id);
        if (!node || !node->script_enabled || node->script_path[0] == '\0') {
            release_slot(slot);
            slot = ScriptSlot{};
        }
    }

    int reloaded = 0;
    for (const auto& node : scene.nodes()) {
        if (!node.script_enabled || node.script_path[0] == '\0') {
            continue;
        }
        const bool call_ready = (sim_running || sim_paused) && node.active;
        const ScriptStatus target = !call_ready
            ? ScriptStatus::Loaded
            : (sim_paused ? ScriptStatus::Paused : ScriptStatus::Running);
        if (ScriptSlot* slot = find_or_alloc_slot(node.id)) {
            if (load_slot(*slot, node.script_path, call_ready, target, node.active)) {
                ++reloaded;
            }
        }
    }

    char msg[128];
    std::snprintf(msg, sizeof(msg), "[Scripting] Hot-reload cycle finished (%d script(s) loaded)", reloaded);
    emit_log(IRIGE_LOG_INFO, msg);
}

void NativeScriptHost::update_all(float dt) noexcept {
    for (auto& slot : slots_) {
        if (slot.node_id != scene::kInvalidNodeId &&
            slot.node_active &&
            slot.status == ScriptStatus::Running &&
            slot.vtable &&
            slot.vtable->on_update) {
            slot.vtable->on_update(slot.script_state, &api_, slot.node_id, dt);
        }
    }
}

ScriptSlotInfo NativeScriptHost::query_slot(scene::NodeId node_id) const noexcept {
    const ScriptSlot* slot = find_slot(node_id);
    if (!slot) {
        return ScriptSlotInfo{};
    }
    return ScriptSlotInfo{
        slot->status,
        slot->script_name,
        slot->status_detail,
        slot->generation,
    };
}

}  // namespace irige::scripting
