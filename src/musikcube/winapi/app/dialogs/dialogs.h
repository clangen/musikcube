#pragma once
#include <windows.h>
#include <optional>
#include <string>
std::optional<std::wstring> PlaylistName(HWND parent, std::wstring initial);
#include <musikcore/playback.hpp>
void AudioSettings(musik::core::api::Context& context, HWND parent);
void ServerSettings(musik::core::api::Context& context, HWND parent);
void AdvancedSettings(musik::core::api::Context& context, HWND parent);
void EqualizerSettings(musik::core::api::Context& context, HWND parent);
SIZE EqualizerMinimum(HWND dialog);
HWND CreateDockedEqualizer(musik::core::api::Context& context, HWND parent);
void ConfigurePlugins(musik::core::api::Context& context, HWND parent);

#include <musikcore/library.hpp>
void ManageDirectories(HWND parent, musik::core::api::Context& context, musik::core::api::Library& library);
