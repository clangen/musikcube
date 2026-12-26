/* consume the binding crate without egui or application services. this checks
the public raw module, native linking, and caller-owned context lifetime. */
use musikcore::ffi::*;
use std::{mem::size_of, ptr};

#[test]
fn raw_context_works_without_the_example_or_runtime_services() {
    /* no plugins, library, or settings are started, so this test cannot
    read or modify the user's music/profile even when run directly with Cargo. */
    assert_eq!(unsafe { mc_abi_version() }, musikcore::ABI_VERSION);

    let options = mc_context_options {
        struct_size: size_of::<mc_context_options>() as u32,
        services: MC_SERVICE_NONE,
        ..Default::default()
    };
    let mut context = ptr::null_mut();
    unsafe {
        assert_eq!(mc_context_create(&options, &mut context, ptr::null_mut()), MC_OK as mc_result);
        assert!(!context.is_null());
        let mut services = MC_SERVICE_ALL;
        assert_eq!(mc_context_get_services(context, &mut services), MC_OK as mc_result);
        assert_eq!(services, MC_SERVICE_NONE);
        assert_eq!(mc_context_dispatch(context), MC_OK as mc_result);
        assert_eq!(mc_context_destroy(&mut context), MC_OK as mc_result);
        assert!(context.is_null());
        assert_eq!(mc_context_destroy(&mut context), MC_OK as mc_result);
    }
}
