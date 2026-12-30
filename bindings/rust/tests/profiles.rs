mod support;

use musikcore::{
    ErrorKind, RemoteEncoder, RemoteLibrarySettings, RemoteTranscoding, SavedRemoteLibrary,
};
use std::{env, fs, process::Command};

#[test]
fn shared_remote_profiles() {
    if env::var_os("MUSIKCORE_PROFILE_TEST_CHILD").is_some() {
        let (mut profiles, mut revision) = RemoteLibrarySettings::load().unwrap();
        assert_eq!(profiles.tabs, [0, 7]);
        assert_eq!(profiles.selected, 7);
        assert_eq!(profiles.servers[0].metadata_port, 8905);
        let mut stale = revision;
        profiles.servers[0].password = "fixture-secret\nline".into();
        profiles.servers[0].encoder = RemoteEncoder::Opus;
        profiles.servers.push(SavedRemoteLibrary {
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
        profiles.set_open(7, false);
        profiles.set_open(8, true);
        profiles.save(&mut revision).unwrap();
        assert_eq!(profiles.save(&mut stale).unwrap_err().kind, ErrorKind::StaleSnapshot);
        let (restored, _) = RemoteLibrarySettings::load().unwrap();
        assert!(restored == profiles);
        assert_eq!(restored.selected, 0);
        profiles.servers.clear();
        profiles.tabs = vec![0];
        profiles.save(&mut revision).unwrap();
        assert!(RemoteLibrarySettings::load().unwrap().0.servers.is_empty());
        return;
    }

    let directory = env::temp_dir().join(format!("musikcube-profile-test-{}", std::process::id()));
    fs::create_dir(&directory).unwrap();
    fs::write(
        directory.join("remote-libraries.json"),
        r#"{"servers":[{"id":7,"host":"home.local","metadata_port":8905}],"tabs":[0,7],"selected":7}"#,
    ).unwrap();
    let output = support::child_output(
        Command::new(env::current_exe().unwrap())
            .env("MUSIKCORE_PROFILE_TEST_CHILD", "1")
            .env("MUSIKCUBE_GUI_CONFIG", &directory)
            .env("APPDATA", &directory)
            .env("XDG_CONFIG_HOME", &directory)
            .arg("--nocapture"),
    );
    fs::remove_dir_all(directory).unwrap();
    assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
}
