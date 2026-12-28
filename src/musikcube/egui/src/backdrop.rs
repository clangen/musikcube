use raw_window_handle::{HasDisplayHandle, RawDisplayHandle};
use wayland_client::{
    Connection, Dispatch, QueueHandle,
    backend::Backend,
    globals::{GlobalListContents, registry_queue_init},
    protocol::wl_registry::{Event, WlRegistry},
};

pub fn enable(cc: &eframe::CreationContext<'_>) -> bool {
    let Some(window) = cc.winit_window() else {
        return false;
    };
    let supported = wayland_blur_available(cc);
    if supported {
        window.set_blur(true);
    } else {
        window.set_transparent(false);
    }
    supported
}

fn wayland_blur_available(cc: &eframe::CreationContext<'_>) -> bool {
    let Ok(handle) = cc.display_handle() else {
        return false;
    };
    let RawDisplayHandle::Wayland(handle) = handle.as_raw() else {
        return false;
    };

    // Borrow winit's live display so the probe sees the compositor for this window.
    let backend = unsafe { Backend::from_foreign_display(handle.display.as_ptr().cast()) };
    let connection = Connection::from_backend(backend);
    let Ok((globals, _queue)) = registry_queue_init::<RegistryProbe>(&connection) else {
        return false;
    };
    let supported = globals.contents().with_list(|entries| {
        entries
            .iter()
            .any(|entry| entry.interface == "org_kde_kwin_blur_manager" && entry.version >= 1)
    });
    globals.destroy();
    supported
}

struct RegistryProbe;

impl Dispatch<WlRegistry, GlobalListContents> for RegistryProbe {
    fn event(
        _: &mut Self,
        _: &WlRegistry,
        _: Event,
        _: &GlobalListContents,
        _: &Connection,
        _: &QueueHandle<Self>,
    ) {
    }
}
