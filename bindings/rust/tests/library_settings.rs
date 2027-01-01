mod support;

use musikcore::{
    DEFAULT_LOCAL_LIBRARY_ID, ErrorKind, LibrarySettings, LocalLibraryOptions, RemoteEncoder,
    RemoteTranscoding, SavedLocalLibrary, SavedRemoteLibrary,
};
use std::{env, fs, process::Command};

#[test]
fn shared_library_settings() {
    if env::var_os("MUSIKCORE_LIBRARY_SETTINGS_TEST_CHILD").is_some() {
        let (mut settings, mut revision) = LibrarySettings::load().unwrap();
        assert_eq!(settings.default_local, LocalLibraryOptions::default());
        assert!(
            settings.default_local.scan_on_startup && settings.default_local.remove_missing_files
        );
        assert_eq!(settings.tabs, [0, 7]);
        assert_eq!(settings.selected, 7);
        assert_eq!(settings.servers[0].metadata_port, 8905);
        assert_eq!(settings.title(10), "Local server");
        assert!(settings.remote(10).unwrap().connect_local);
        settings.validate().unwrap();
        let mut stale = revision;
        settings.servers[0].password = "fixture-secret\nline".into();
        settings.servers[0].encoder = RemoteEncoder::Opus;
        settings.servers.push(SavedRemoteLibrary {
            id: 8,
            name: "Studio".into(),
            host: "studio.local".into(),
            streaming: RemoteTranscoding::Unrecognized,
            encoder: RemoteEncoder::Vorbis,
            bitrate: 192,
            tls: true,
            allow_untrusted: true,
            control_playback_on_server: true,
            ..Default::default()
        });
        let root = std::path::PathBuf::from(env::var_os("MUSIKCUBE_GUI_CONFIG").unwrap());
        settings.default_local.scan_on_startup = false;
        settings.locals.push(SavedLocalLibrary {
            id: 9,
            name: "Música".into(),
            directory: root.join("vinyl").to_str().unwrap().into(),
            options: LocalLibraryOptions {
                remove_missing_files: false,
                ..Default::default()
            },
        });
        settings.set_open(7, false);
        assert_eq!(settings.selected, 0);
        settings.set_open(9, true);
        settings.set_open(8, true);
        settings.set_open(DEFAULT_LOCAL_LIBRARY_ID, false);
        assert_eq!(settings.tabs, [9, 8]);
        assert_eq!(settings.selected, 9);
        settings.save(&mut revision).unwrap();
        assert_eq!(settings.save(&mut stale).unwrap_err().kind, ErrorKind::StaleSnapshot);
        let (restored, _) = LibrarySettings::load().unwrap();
        assert!(restored == settings);
        assert_eq!(restored.title(9), "Música");
        assert_eq!(restored.title(8), "Studio");
        assert!(restored.remote(9).is_none());
        assert!(restored.remote(10).unwrap().host.is_empty());
        restored.validate().unwrap();

        settings.servers[0].id = 9;
        assert_eq!(settings.save(&mut revision).unwrap_err().kind, ErrorKind::InvalidArgument);
        settings.servers[0].id = 7;
        settings.set_open(9, false);
        assert_eq!(settings.selected, 8);
        settings.set_open(8, false);
        settings.servers.clear();
        settings.locals.clear();
        settings.default_local = LocalLibraryOptions::default();
        assert!(settings == LibrarySettings::default());
        settings.save(&mut revision).unwrap();
        assert!(LibrarySettings::load().unwrap().0 == settings);
        return;
    }

    let directory =
        env::temp_dir().join(format!("musikcube-library-settings-{}", std::process::id()));
    fs::create_dir(&directory).unwrap();
    fs::write(
        directory.join("libraries.json"),
        r#"{
            "locals":[],
            "servers":[
                {"id":7,"host":"home.local","metadata_port":8905},
                {"id":10,"host":"","connect_local":true}
            ],
            "tabs":[0,7],
            "selected":7
        }"#,
    )
    .unwrap();
    let output = support::child_output(
        Command::new(env::current_exe().unwrap())
            .env("MUSIKCORE_LIBRARY_SETTINGS_TEST_CHILD", "1")
            .env("MUSIKCUBE_GUI_CONFIG", &directory)
            .env("APPDATA", &directory)
            .env("XDG_CONFIG_HOME", &directory)
            .arg("--nocapture"),
    );
    fs::remove_dir_all(directory).unwrap();
    assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
}
