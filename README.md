<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="images/logo-on-dark.png">
    <img alt="Playtube" src="images/logo-on-light.png" width="300">
  </picture>
</h1>

<p align="center">An unofficial Android port of <a href="https://github.com/LowganDev/PlaytubePS4">Playtube</a>, the YouTube client for the PS4.<br>
No ads, sponsor segments skipped, your account if you want it.</p>

This is a modified version of Playtube 1.8.1 by Logan ([LowganDev/PlaytubePS4](https://github.com/LowganDev/PlaytubePS4)).
The Android port and its touch interface were added in December 2026. The original developer did not make this port
and does not support it, so please do not report Android problems there.

Playtube is not affiliated with Google or YouTube.

**[Download the APK](https://github.com/Abtrifunyun/playtube-android/releases/latest)** (64-bit phones, Android 11 or newer)

## VPN: read this first

**Turn your VPN off for Playtube, or videos may not play.** YouTube often refuses video requests that come from a VPN's
address. Lists and search can still load, but opening a video fails with a message that YouTube is blocking the
connection or wants to check that you are not a bot.

- Turn the VPN off, or leave Playtube out of it in your VPN app (often called split tunnelling).
- Then leave Playtube and come back to it. It forgets the earlier refusal and asks YouTube again.
- Settings has an "Invidious fallback" where you can enter the address of an Invidious instance. It is asked when
  YouTube refuses. This has not been tested on Android.

The app has no way around a blocked VPN address.

## Features

- **Portrait and landscape,** with a touch interface: Home, Shorts, Subscriptions and You.
- **Player:** double tap to skip, hold for 2x, pinch to fill the screen, drag down for a mini player.
- **Quality up to 4K** with hardware decoding, speed, captions, transcript, chapters, queue, sleep timer, loop and
  audio only.
- **Background play** with the screen off, notification controls and a pop-out window.
- **[SponsorBlock](https://sponsor.ajay.app)** skips sponsors, self-promotion, reminders, intros and outros.
- **Comments, live chat,** channel pages, playlists, mixes, hashtags and Explore.
- **Downloads** to watch later without a connection.
- **Sign in with a code** for your own YouTube account, or use it without one.
- **Links from other apps:** turn on "Open supported links" for Playtube in Android's app info.

## State of this port

It runs on a Galaxy S25 Ultra and in the Android 14 emulator. It needs Android 11 or newer on a 64-bit phone.

- Signing in works. Liking, commenting, editing playlists, the bell and account history have had little or no testing.
- Voice search, screen casting and Bluetooth buttons are not tested.
- Captions may come in the app's language only, when YouTube refuses the caption file.
- Trending and Podcasts are searches, because YouTube no longer gives those pages to this kind of client.
- Not there: uploading, going live, Premium and purchases, real Chromecast, and videos playing inside the list.

## Installing

1. Download the `.apk` from the [latest release](https://github.com/Abtrifunyun/playtube-android/releases/latest).
2. Open it on the phone. Android asks you to allow installs from your browser or file app, and may show a warning
   because the app does not come from the Play Store.
3. The app does not update itself. New versions are installed over the old one the same way.

## Building

You need JDK 17, the Android SDK (platform 37.2, NDK 30.0.16248370, CMake 3.31.6) and a Linux
system or WSL with Ubuntu for the native libraries.

1. In Linux or WSL, build mpv, FFmpeg, curl and Mbed TLS. The recipes come from
   [libmpv-android](https://github.com/jarnedemeulemeester/libmpv-android) at a fixed commit.

   ```
   sudo bash scripts/android/wsl-install-tools.sh
   bash scripts/android/wsl-fetch.sh
   bash scripts/android/wsl-build.sh arm64 x86_64
   bash scripts/android/wsl-export.sh arm64-v8a x86_64
   ```

2. Unpack the source of [SDL2 2.32.10](https://github.com/libsdl-org/SDL/releases/tag/release-2.32.10) to
   `deps/SDL2-2.32.10`.
3. Set `JAVA_HOME` to JDK 17 and `ANDROID_HOME` to the SDK, then run `./gradlew assembleRelease -Pabis=arm64-v8a` in
   `android/` (`gradlew.bat` on Windows). The APK is in `android/app/build/outputs/apk/release/`, signed with your own
   debug key.

The PS4 and Linux builds of the original are still in this source. For the PS4, use the
[original project](https://github.com/LowganDev/PlaytubePS4).

## Licence and source

Playtube is free software under the GNU General Public License v3.0 (see [LICENSE](LICENSE)), and so is this port. It is
built with third-party components under their own licences, listed in [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES). Each release
has the source of its libraries attached.
