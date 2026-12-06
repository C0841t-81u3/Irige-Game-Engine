//! Example Rust native script for Irige Game Engine.
//! Smoothly advances the sun azimuth angle over the stable C11 script ABI.

use core::f32::consts::TAU;
use core::ffi::{c_char, c_void};

pub const IRIGE_SCRIPT_ABI_VERSION: u32 = 1;

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum IrigeLogLevel {
    Info = 0,
    Warn = 1,
    Error = 2,
}

pub type IrigeNodeId = u64;

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct IrigeVec3 {
    pub x: f32,
    pub y: f32,
    pub z: f32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct IrigeTransform {
    pub position: IrigeVec3,
    pub rotation_deg: IrigeVec3,
    pub scale: IrigeVec3,
}

#[repr(C)]
pub struct IrigeEngineAPI {
    pub ctx: *mut c_void,
    pub log: Option<unsafe extern "C" fn(ctx: *mut c_void, level: IrigeLogLevel, message: *const c_char)>,
    pub find_node: Option<unsafe extern "C" fn(ctx: *mut c_void, name: *const c_char) -> IrigeNodeId>,
    pub get_node_transform: Option<
        unsafe extern "C" fn(ctx: *mut c_void, node_id: IrigeNodeId, out_transform: *mut IrigeTransform) -> i32,
    >,
    pub set_node_transform: Option<
        unsafe extern "C" fn(ctx: *mut c_void, node_id: IrigeNodeId, transform: *const IrigeTransform) -> i32,
    >,
    pub get_sun_angle: Option<unsafe extern "C" fn(ctx: *mut c_void) -> f32>,
    pub set_sun_angle: Option<unsafe extern "C" fn(ctx: *mut c_void, angle_radians: f32)>,
    pub get_entity_count: Option<unsafe extern "C" fn(ctx: *mut c_void) -> u32>,
    pub spawn_swarm: Option<unsafe extern "C" fn(ctx: *mut c_void, count: u32) -> u32>,
    pub get_character_grounded: Option<unsafe extern "C" fn(ctx: *mut c_void, node_id: IrigeNodeId) -> i32>,
    pub apply_character_impulse: Option<
        unsafe extern "C" fn(ctx: *mut c_void, node_id: IrigeNodeId, impulse: *const IrigeVec3) -> i32,
    >,
    pub play_audio_node: Option<unsafe extern "C" fn(ctx: *mut c_void, node_id: i32) -> i32>,
    pub stop_audio_node: Option<unsafe extern "C" fn(ctx: *mut c_void, node_id: i32) -> i32>,
    pub set_audio_volume: Option<unsafe extern "C" fn(ctx: *mut c_void, node_id: i32, volume: f32) -> i32>,
    pub play_animation: Option<unsafe extern "C" fn(ctx: *mut c_void, node_id: i32, clip_index: i32, crossfade_sec: f32) -> i32>,
}

#[repr(C)]
pub struct IrigeScriptVTable {
    pub abi_version: u32,
    pub script_name: *const c_char,
    pub on_ready: Option<unsafe extern "C" fn(api: *const IrigeEngineAPI, self_node: IrigeNodeId) -> *mut c_void>,
    pub on_update: Option<
        unsafe extern "C" fn(script_state: *mut c_void, api: *const IrigeEngineAPI, self_node: IrigeNodeId, dt: f32),
    >,
    pub on_shutdown: Option<
        unsafe extern "C" fn(script_state: *mut c_void, api: *const IrigeEngineAPI, self_node: IrigeNodeId),
    >,
}

// SAFETY: VTable holds only immutable static metadata and C function pointers.
unsafe impl Sync for IrigeScriptVTable {}

struct DayCycleState {
    angular_speed: f32,
}

const SCRIPT_NAME: &[u8] = b"rust_day_cycle\0";
const READY_MSG: &[u8] = b"[Rust/rust_day_cycle] Ready - animating sun azimuth\0";
const SHUTDOWN_MSG: &[u8] = b"[Rust/rust_day_cycle] Shutdown\0";

#[inline]
unsafe fn emit_log(api: *const IrigeEngineAPI, level: IrigeLogLevel, msg: &'static [u8]) {
    if let Some(api_ref) = unsafe { api.as_ref() } {
        if let Some(log_fn) = api_ref.log {
            unsafe { log_fn(api_ref.ctx, level, msg.as_ptr().cast::<c_char>()) };
        }
    }
}

unsafe extern "C" fn on_ready(api: *const IrigeEngineAPI, _self_node: IrigeNodeId) -> *mut c_void {
    unsafe { emit_log(api, IrigeLogLevel::Info, READY_MSG) };
    let state = Box::new(DayCycleState { angular_speed: 0.35 });
    Box::into_raw(state).cast::<c_void>()
}

unsafe extern "C" fn on_update(
    script_state: *mut c_void,
    api: *const IrigeEngineAPI,
    _self_node: IrigeNodeId,
    dt: f32,
) {
    if script_state.is_null() || api.is_null() || !dt.is_finite() || dt <= 0.0 {
        return;
    }
    let state = unsafe { &*script_state.cast::<DayCycleState>() };
    let api_ref = unsafe { &*api };
    if let (Some(get_sun), Some(set_sun)) = (api_ref.get_sun_angle, api_ref.set_sun_angle) {
        let current = unsafe { get_sun(api_ref.ctx) };
        let mut next = current + state.angular_speed * dt;
        if next >= TAU || next < 0.0 {
            next = next.rem_euclid(TAU);
        }
        unsafe { set_sun(api_ref.ctx, next) };
    }
}

unsafe extern "C" fn on_shutdown(
    script_state: *mut c_void,
    api: *const IrigeEngineAPI,
    _self_node: IrigeNodeId,
) {
    unsafe { emit_log(api, IrigeLogLevel::Info, SHUTDOWN_MSG) };
    if !script_state.is_null() {
        unsafe { drop(Box::from_raw(script_state.cast::<DayCycleState>())) };
    }
}

static VTABLE: IrigeScriptVTable = IrigeScriptVTable {
    abi_version: IRIGE_SCRIPT_ABI_VERSION,
    script_name: SCRIPT_NAME.as_ptr().cast::<c_char>(),
    on_ready: Some(on_ready),
    on_update: Some(on_update),
    on_shutdown: Some(on_shutdown),
};

#[no_mangle]
pub extern "C" fn irige_script_entry() -> *const IrigeScriptVTable {
    &VTABLE
}
