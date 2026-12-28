use raw_window_handle::{HasDisplayHandle, HasWindowHandle, RawDisplayHandle, RawWindowHandle};
use wayland_client::{
    Connection, Dispatch, EventQueue, Proxy, QueueHandle, WEnum,
    backend::{Backend, ObjectId},
    globals::{GlobalListContents, registry_queue_init},
    protocol::{
        wl_compositor::WlCompositor,
        wl_region::WlRegion,
        wl_registry::{Event, WlRegistry},
        wl_surface::WlSurface,
    },
};
use wayland_protocols::ext::background_effect::v1::client::{
    ext_background_effect_manager_v1::{self as manager, ExtBackgroundEffectManagerV1},
    ext_background_effect_surface_v1::ExtBackgroundEffectSurfaceV1,
};

pub enum Backdrop {
    Standard(StandardBackdrop),
    LegacyKde,
}

impl Backdrop {
    pub fn detect(cc: &eframe::CreationContext<'_>) -> Option<Self> {
        let RawDisplayHandle::Wayland(display) = cc.display_handle().ok()?.as_raw() else {
            return None;
        };
        let RawWindowHandle::Wayland(window) = cc.window_handle().ok()?.as_raw() else {
            return None;
        };

        // eframe owns both handles for the lifetime of the root viewport.
        let backend = unsafe { Backend::from_foreign_display(display.display.as_ptr().cast()) };
        let connection = Connection::from_backend(backend);
        let (globals, mut queue) = registry_queue_init::<Capabilities>(&connection).ok()?;
        let qh = queue.handle();
        let result = if let Ok(manager) =
            globals.bind::<ExtBackgroundEffectManagerV1, _, _>(&qh, 1..=1, ())
        {
            let mut capabilities = Capabilities::default();
            let compositor = globals.bind::<WlCompositor, _, _>(&qh, 1..=1, ()).ok()?;
            let surface_id = unsafe {
                ObjectId::from_ptr(WlSurface::interface(), window.surface.as_ptr().cast())
            }
            .ok()?;
            let surface = WlSurface::from_id(&connection, surface_id).ok()?;
            let effect = manager.get_background_effect(&surface, &qh, ());
            let region = compositor.create_region(&qh, ());
            // The compositor clips this rectangle to the surface, including after a resize.
            region.add(0, 0, i32::MAX, i32::MAX);
            queue.roundtrip(&mut capabilities).ok()?;
            Some(Self::Standard(StandardBackdrop {
                manager,
                effect,
                region,
                queue,
                capabilities,
            }))
        } else if globals.contents().with_list(|entries| {
            entries.iter().any(|entry| entry.interface == "org_kde_kwin_blur_manager")
        }) {
            Some(Self::LegacyKde)
        } else {
            None
        };
        globals.destroy();
        result
    }

    pub fn available(&self) -> bool {
        match self {
            Self::Standard(backdrop) => backdrop.capabilities.blur,
            Self::LegacyKde => true,
        }
    }

    pub fn refresh(&mut self) {
        if let Self::Standard(backdrop) = self
            && backdrop.queue.dispatch_pending(&mut backdrop.capabilities).is_err()
        {
            backdrop.capabilities.blur = false;
        }
    }

    pub fn apply(&self, window: &winit::window::Window, enabled: bool) {
        if let Self::Standard(backdrop) = self {
            backdrop.effect.set_blur_region(enabled.then_some(&backdrop.region));
        } else {
            window.set_blur(enabled);
        }
        window.set_transparent(enabled);
    }
}

pub struct StandardBackdrop {
    manager: ExtBackgroundEffectManagerV1,
    effect: ExtBackgroundEffectSurfaceV1,
    region: WlRegion,
    queue: EventQueue<Capabilities>,
    capabilities: Capabilities,
}

impl Drop for StandardBackdrop {
    fn drop(&mut self) {
        self.effect.destroy();
        self.region.destroy();
        self.manager.destroy();
    }
}

#[derive(Default)]
struct Capabilities {
    blur: bool,
}

impl Dispatch<WlRegistry, GlobalListContents> for Capabilities {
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

impl Dispatch<ExtBackgroundEffectManagerV1, ()> for Capabilities {
    fn event(
        state: &mut Self,
        _: &ExtBackgroundEffectManagerV1,
        event: manager::Event,
        _: &(),
        _: &Connection,
        _: &QueueHandle<Self>,
    ) {
        match event {
            manager::Event::Capabilities {
                flags,
            } => {
                let flags = match flags {
                    WEnum::Value(flags) => flags,
                    WEnum::Unknown(bits) => manager::Capability::from_bits_truncate(bits),
                };
                state.blur = flags.contains(manager::Capability::Blur);
            }
            _ => {}
        }
    }
}

wayland_client::delegate_noop!(Capabilities: ignore WlCompositor);
wayland_client::delegate_noop!(Capabilities: ignore WlRegion);
wayland_client::delegate_noop!(Capabilities: ignore ExtBackgroundEffectSurfaceV1);
