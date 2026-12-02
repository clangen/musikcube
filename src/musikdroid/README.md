# musikdroid

`musikdroid` is an android app that is used to stream music from, or remote control, existing `musikcube` installations (windows, macos, or linux clients). it is written in `kotlin`.

## Server compatibility

musikdroid 4.0.0 requires musikcube 4.0.0 (WebSocket API 21) or later for remote control. Older servers can still supply a library for phone streaming. Upgrade older Android clients when upgrading the server because version 4 changed the playback overview fields.

# building

From this directory, run `./gradlew :app:assembleDebug` with JDK 17 and Android SDK Platform 37.0 installed. The APK requires Android 8.1 (API 27) or newer. For a distribution with Firebase enabled, supply `app/google-services.json` before building.

# attribution

the following icons were taken from [the noun project](https://thenounproject.com) under the [creative commons 3.0 license](https://creativecommons.org/licenses/by/3.0/)
- https://thenounproject.com/search/?q=remote&i=658529
- https://thenounproject.com/iconsguru/collection/audio/?oq=audio&cidx=0&i=1052418
