//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include <stdafx.h>
#include <musikcore/paths.hpp>
#include <musikcore/common/Filesystem.h>
#include <nlohmann/json.hpp>
#include <cursespp/Colors.h>
#include <fstream>
#include <set>
#include <filesystem>

/* this whole source unit is freaking bananas, but the curses interface
for setting colors is awful. i'm sorry for anyone who has to do work in here. */

namespace fs = std::filesystem;

using namespace musik::core;
using namespace cursespp;
using namespace nlohmann;

/* if the terminal supports custom colors, these are the palette
indices we'll use to store them */
#define THEME_COLOR_BACKGROUND 16
#define THEME_COLOR_FOREGROUND 17
#define THEME_COLOR_FRAME_FOCUSED 18
#define THEME_COLOR_FRAME_IMPORTANT 19
#define THEME_COLOR_TEXT_FOCUSED 20
#define THEME_COLOR_TEXT_ACTIVE 21
#define THEME_COLOR_TEXT_DISABLED 22
#define THEME_COLOR_TEXT_HIDDEN 23
#define THEME_COLOR_TEXT_WARNING 24
#define THEME_COLOR_TEXT_ERROR 25
#define THEME_COLOR_OVERLAY_BACKGROUND 26
#define THEME_COLOR_OVERLAY_FOREGROUND 27
#define THEME_COLOR_OVERLAY_BORDER 28
#define THEME_COLOR_OVERLAY_FOCUSED_FRAME 29
#define THEME_COLOR_OVERLAY_FOCUSED_TEXT 30
#define THEME_COLOR_SHORTCUTS_BACKGROUND 31
#define THEME_COLOR_SHORTCUTS_FOREGROUND 32
#define THEME_COLOR_SHORTCUTS_BACKGROUND_FOCUSED 33
#define THEME_COLOR_SHORTCUTS_FOREGROUND_FOCUSED 34
#define THEME_COLOR_BUTTON_BACKGROUND_NORMAL 35
#define THEME_COLOR_BUTTON_FOREGROUND_NORMAL 36
#define THEME_COLOR_BUTTON_BACKGROUND_ACTIVE 37
#define THEME_COLOR_BUTTON_FOREGROUND_ACTIVE 38
#define THEME_COLOR_BANNER_BACKGROUND 39
#define THEME_COLOR_BANNER_FOREGROUND 40
#define THEME_COLOR_LIST_HEADER_BACKGROUND 41
#define THEME_COLOR_LIST_HEADER_FOREGROUND 42
#define THEME_COLOR_LIST_HEADER_HIGHLIGHTED_BACKGROUND 43
#define THEME_COLOR_LIST_HEADER_HIGHLIGHTED_FOREGROUND 44
#define THEME_COLOR_LIST_ITEM_HIGHLIGHTED_BACKGROUND 45
#define THEME_COLOR_LIST_ITEM_HIGHLIGHTED_FOREGROUND 46
#define THEME_COLOR_LIST_ITEM_ACTIVE_BACKGROUND 47
#define THEME_COLOR_LIST_ITEM_ACTIVE_FOREGROUND 48
#define THEME_COLOR_LIST_ITEM_ACTIVE_HIGHLIGHTED_BACKGROUND 49
#define THEME_COLOR_LIST_ITEM_ACTIVE_HIGHLIGHTED_FOREGROUND 50
#define THEME_COLOR_FOOTER_BACKGROUND 51
#define THEME_COLOR_FOOTER_FOREGROUND 52
#define THEME_COLOR_HEADER_BACKGROUND 53
#define THEME_COLOR_HEADER_FOREGROUND 54
#define THEME_COLOR_LIST_ITEM_HIGHLIGHTED_UNFOCUSED_BACKGROUND 55
#define THEME_COLOR_LIST_ITEM_HIGHLIGHTED_UNFOCUSED_FOREGROUND 56
#define THEME_COLOR_LAST THEME_COLOR_LIST_ITEM_HIGHLIGHTED_UNFOCUSED_FOREGROUND

/* user-readable names for the color identifiers above. these are
used as key names in the config files */
#define JSON_KEY_COLOR_BACKGROUND "background"
#define JSON_KEY_COLOR_FOREGROUND "foreground"
#define JSON_KEY_COLOR_FRAME_FOCUSED "frame_focused"
#define JSON_KEY_COLOR_FRAME_IMPORTANT "frame_important"
#define JSON_KEY_COLOR_TEXT_FOCUSED "text_focused"
#define JSON_KEY_COLOR_TEXT_ACTIVE "text_active"
#define JSON_KEY_COLOR_TEXT_DISABLED "text_disabled"
#define JSON_KEY_COLOR_TEXT_HIDDEN "text_hidden"
#define JSON_KEY_COLOR_TEXT_WARNING "text_warning"
#define JSON_KEY_COLOR_TEXT_ERROR "text_error"
#define JSON_KEY_COLOR_OVERLAY_BACKGROUND "overlay_background"
#define JSON_KEY_COLOR_OVERLAY_FOREGROUND "overlay_foreground"
#define JSON_KEY_COLOR_OVERLAY_BORDER "overlay_border"
#define JSON_KEY_COLOR_OVERLAY_FOCUSED_BORDER "overlay_focused_border"
#define JSON_KEY_COLOR_OVERLAY_FOCUSED_TEXT "overlay_focused_text"
#define JSON_KEY_COLOR_SHORTCUTS_BACKGROUND "shortcuts_background"
#define JSON_KEY_COLOR_SHORTCUTS_FOREGROUND "shortcuts_foreground"
#define JSON_KEY_COLOR_SHORTCUTS_BACKGROUND_FOCUSED "shortcuts_background_focused"
#define JSON_KEY_COLOR_SHORTCUTS_FOREGROUND_FOCUSED "shortcuts_foreground_focused"
#define JSON_KEY_COLOR_BUTTON_BACKGROUND_NORMAL "button_background_normal"
#define JSON_KEY_COLOR_BUTTON_FOREGROUND_NORMAL "button_foreground_normal"
#define JSON_KEY_COLOR_BUTTON_BACKGROUND_ACTIVE "button_background_active"
#define JSON_KEY_COLOR_BUTTON_FOREGROUND_ACTIVE "button_foreground_active"
#define JSON_KEY_COLOR_HEADER_BACKGROUND "header_background"
#define JSON_KEY_COLOR_HEADER_FOREGROUND "header_foreground"
#define JSON_KEY_COLOR_FOOTER_BACKGROUND "footer_background"
#define JSON_KEY_COLOR_FOOTER_FOREGROUND "footer_foreground"
#define JSON_KEY_COLOR_BANNER_BACKGROUND "banner_background"
#define JSON_KEY_COLOR_BANNER_FOREGROUND "banner_foreground"
#define JSON_KEY_COLOR_LIST_HEADER_BACKGROUND "list_header_background"
#define JSON_KEY_COLOR_LIST_HEADER_FOREGROUND "list_header_foreground"
#define JSON_KEY_COLOR_LIST_HEADER_HIGHLIGHTED_BACKGROUND "list_header_highlighted_background"
#define JSON_KEY_COLOR_LIST_HEADER_HIGHLIGHTED_FOREGROUND "list_header_highlighted_foreground"
#define JSON_KEY_COLOR_LIST_ITEM_HIGHLIGHTED_BACKGROUND "list_item_highlighted_background"
#define JSON_KEY_COLOR_LIST_ITEM_HIGHLIGHTED_FOREGROUND "list_item_highlighted_foreground"
#define JSON_KEY_COLOR_LIST_ITEM_HIGHLIGHTED_UNFOCUSED_BACKGROUND "list_item_highlighted_unfocused_background"
#define JSON_KEY_COLOR_LIST_ITEM_HIGHLIGHTED_UNFOCUSED_FOREGROUND "list_item_highlighted_unfocused_foreground"
#define JSON_KEY_COLOR_LIST_ITEM_ACTIVE_BACKGROUND "list_item_active_background"
#define JSON_KEY_COLOR_LIST_ITEM_ACTIVE_FOREGROUND "list_item_active_foreground"
#define JSON_KEY_COLOR_LIST_ITEM_ACTIVE_HIGHLIGHTED_BACKGROUND "list_item_active_highlighted_background"
#define JSON_KEY_COLOR_LIST_ITEM_ACTIVE_HIGHLIGHTED_FOREGROUND "list_item_active_highlighted_foreground"

#define JSON_KEY_NAME "name"
#define JSON_KEY_SCHEMA_VERSION "schemaVersion"
#define JSON_KEY_COLORS "colors"
#define JSON_KEY_HEX "hex"
#define JSON_KEY_PALETTE "palette"

#define JSON_CURRENT_SCHEMA_VERSION 1

/* if we can't set custom colors, but we have the full 256 color
palette, use ones that most closely match our desired colors */
#define COLOR_256_GREEN 148
#define COLOR_256_RED 167
#define COLOR_256_DARK_RED 131
#define COLOR_256_YELLOW 185
#define COLOR_256_DARK_GRAY 236
#define COLOR_256_MEDIUM_GRAY 240
#define COLOR_256_ORANGE 208
#define COLOR_256_BLUE 123
#define COLOR_256_OFFWHITE 251

#define SCALE(x) ((x * 1000) / 255)

/* the first 16 colors depend on the terminal theme. search the fixed
6x6x6 color cube and the 24 shades of gray in the xterm palette. */
static int closestPaletteColor(int red, int green, int blue, int first = 16) {
    constexpr int levels[] = { 0, 95, 135, 175, 215, 255 };
    int closest = 16;
    int bestDistance = 3 * 255 * 255 + 1;
    for (int index = first; index < 256; ++index) {
        const int cube = index - 16;
        const int gray = 8 + 10 * (index - 232);
        const int dr = red - (index < 232 ? levels[cube / 36] : gray);
        const int dg = green - (index < 232 ? levels[cube / 6 % 6] : gray);
        const int db = blue - (index < 232 ? levels[cube % 6] : gray);
        const int distance = dr * dr + dg * dg + db * db;
        if (distance < bestDistance) {
            closest = index;
            bestDistance = distance;
        }
    }
    return closest;
}

struct ThemeColor {
    ThemeColor() {
        Set(0, 0, 0, 0, -1);
    }

    void Set(int colorId, int r, int g, int b, int palette) {
        this->colorId = colorId;
        this->r = r;
        this->g = g;
        this->b = b;
        this->palette = palette;
    }

    void Set(const json& obj) {
        if (!obj.is_null()) {
            std::string hex = obj.value(JSON_KEY_HEX, "");
            long palette = obj.value(JSON_KEY_PALETTE, -1);

            if (hex.length() == 7 && hex[0] == '#') {
                int rgb = strtol(hex.substr(1).c_str(), 0, 16);
                this->b = rgb & 0x0000ff;
                this->r = rgb >> 16;
                this->g = (rgb >> 8) & 0x0000ff;
                if (palette == -1) {
                    this->palette = closestPaletteColor(this->r, this->g, this->b);
                }
            }
            else if (palette > 15 && palette < 256) {
                /* we may have already been initialized with a default
                color. but if we have a palette color, clear the RGB
                values and prefer the value from the theme. */
                this->r = this->b = this->g = -1;
            }

            if (palette != -1) {
                this->palette = palette;
            }
        }
    }

    int Id(Colors::Mode mode, int defaultValue) {
        if (mode == Colors::Basic) {
            return defaultValue;
        }
        else if (mode == Colors::Palette) {
            return this->palette;
        }
        else {
            if (this->colorId > 15 && this->r >= 0 && this->g >= 0 && this->b >= 0) {
                init_color(this->colorId, SCALE(this->r), SCALE(this->g), SCALE(this->b));
                return this->colorId;
            }
            else {
                /* if RGB mode was requested but no RGB value exists, fall back to the
                palette value. */
                return this->palette;
            }
        }
        return -1;
    }

    int colorId;
    int r, g, b;
    int palette;
};

struct Theme {
    Theme() {
        this->name = "default";
        this->Reset();
    }

    void Reset() {
        /* main */
        background.Set(THEME_COLOR_BACKGROUND, 24, 24, 20, -1);
        foreground.Set(THEME_COLOR_FOREGROUND, 220, 220, 220, COLOR_256_OFFWHITE);
        focusedFrame.Set(THEME_COLOR_FRAME_FOCUSED, 220, 82, 86, COLOR_256_RED);
        importantFrame.Set(THEME_COLOR_FRAME_IMPORTANT, 102, 217, 238, COLOR_256_BLUE);

        /* text */
        textFocused.Set(THEME_COLOR_TEXT_FOCUSED, 220, 82, 86, COLOR_256_RED);
        textActive.Set(THEME_COLOR_TEXT_ACTIVE, 166, 226, 46, COLOR_256_GREEN);
        textDisabled.Set(THEME_COLOR_TEXT_DISABLED, 128, 128, 128, COLOR_256_MEDIUM_GRAY);
        textHidden.Set(THEME_COLOR_TEXT_HIDDEN, 66, 66, 56, COLOR_BLACK);
        textWarning.Set(THEME_COLOR_TEXT_WARNING, 230, 220, 116, COLOR_256_YELLOW);
        textError.Set(THEME_COLOR_TEXT_ERROR, 220, 82, 86, COLOR_256_RED);

        /* overlay */
        overlayBackground.Set(THEME_COLOR_OVERLAY_BACKGROUND, 66, 66, 56, COLOR_256_MEDIUM_GRAY);
        overlayForeground.Set(THEME_COLOR_OVERLAY_FOREGROUND, 220, 220, 220, COLOR_256_OFFWHITE);
        overlayBorder.Set(THEME_COLOR_OVERLAY_BORDER, 102, 217, 238, COLOR_256_BLUE);
        overlayFocusedFrame.Set(THEME_COLOR_OVERLAY_FOCUSED_FRAME, 220, 82, 86, COLOR_256_RED);
        overlayFocusedText.Set(THEME_COLOR_OVERLAY_FOCUSED_TEXT, 220, 82, 86, COLOR_256_RED);

        /* shortcut bar */
        shortcutsBackground.Set(THEME_COLOR_SHORTCUTS_BACKGROUND, 66, 66, 56, COLOR_256_MEDIUM_GRAY);
        shortcutsForeground.Set(THEME_COLOR_SHORTCUTS_FOREGROUND, 230, 220, 116, COLOR_256_YELLOW);
        focusedShortcutsBackground.Set(THEME_COLOR_SHORTCUTS_BACKGROUND_FOCUSED, 175, 66, 71, COLOR_256_DARK_RED);
        focusedShortcutsForeground.Set(THEME_COLOR_SHORTCUTS_FOREGROUND_FOCUSED, 220, 220, 220, COLOR_256_OFFWHITE);

        /* buttons */
        buttonBackgroundNormal.Set(THEME_COLOR_BUTTON_BACKGROUND_NORMAL, 230, 220, 116, COLOR_256_YELLOW);
        buttonForegroundNormal.Set(THEME_COLOR_BUTTON_FOREGROUND_NORMAL, 24, 24, 20, COLOR_BLACK);
        buttonBackgroundActive.Set(THEME_COLOR_BUTTON_BACKGROUND_ACTIVE, 166, 226, 46, COLOR_256_GREEN);
        buttonForegroundActive.Set(THEME_COLOR_BUTTON_FOREGROUND_ACTIVE, 24, 24, 20, COLOR_BLACK);

        /* header */
        headerBackground.Set(THEME_COLOR_HEADER_BACKGROUND, 24, 24, 20, -1);
        headerForeground.Set(THEME_COLOR_HEADER_FOREGROUND, 128, 128, 128, COLOR_256_MEDIUM_GRAY);

        /* footer */
        footerBackground.Set(THEME_COLOR_FOOTER_BACKGROUND, 102, 217, 238, COLOR_256_BLUE);
        footerForeground.Set(THEME_COLOR_FOOTER_FOREGROUND, 24, 24, 20, COLOR_BLACK);

        /* banner */
        bannerBackground.Set(THEME_COLOR_BANNER_BACKGROUND, 255, 150, 32, COLOR_256_ORANGE);
        bannerForeground.Set(THEME_COLOR_BANNER_FOREGROUND, 24, 24, 20, COLOR_BLACK);

        /* listview */
        listHeaderBackground.Set(THEME_COLOR_LIST_HEADER_BACKGROUND, 36, 36, 31, -1);
        listHeaderForeground.Set(THEME_COLOR_LIST_HEADER_FOREGROUND, 166, 226, 46, COLOR_256_GREEN);
        listHeaderHighlightedBackground.Set(THEME_COLOR_LIST_HEADER_HIGHLIGHTED_BACKGROUND, 166, 226, 46, COLOR_256_GREEN);
        listHeaderHighlightedForeground.Set(THEME_COLOR_LIST_HEADER_HIGHLIGHTED_FOREGROUND, 36, 36, 31, COLOR_BLACK);
        listHighlightedBackground.Set(THEME_COLOR_LIST_ITEM_HIGHLIGHTED_BACKGROUND, 166, 226, 46, COLOR_256_GREEN);
        listHighlightedForeground.Set(THEME_COLOR_LIST_ITEM_HIGHLIGHTED_FOREGROUND, 24, 24, 20, COLOR_BLACK);
        listUnfocusedBackground.Set(THEME_COLOR_LIST_ITEM_HIGHLIGHTED_UNFOCUSED_BACKGROUND, 48, 48, 48, COLOR_256_DARK_GRAY);
        listUnfocusedForeground.Set(THEME_COLOR_LIST_ITEM_HIGHLIGHTED_UNFOCUSED_FOREGROUND, 198, 198, 198, COLOR_256_OFFWHITE);
        listActiveBackground.Set(THEME_COLOR_LIST_ITEM_ACTIVE_BACKGROUND, 66, 66, 56, COLOR_256_MEDIUM_GRAY);
        listActiveForeground.Set(THEME_COLOR_LIST_ITEM_ACTIVE_FOREGROUND, 230, 220, 116, COLOR_256_YELLOW);
        listActiveHighlightedBackground.Set(THEME_COLOR_LIST_ITEM_ACTIVE_HIGHLIGHTED_BACKGROUND, 230, 220, 116, COLOR_256_YELLOW);
        listActiveHighlightedForeground.Set(THEME_COLOR_LIST_ITEM_ACTIVE_HIGHLIGHTED_FOREGROUND, 24, 24, 20, COLOR_BLACK);
    }

    bool LoadFromFile(const std::string& fn) {
        if (!fn.size()) {
            return false;
        }

        bool success = false;

        std::ifstream file(musik::core::sdk::fs::pathFromUtf8(fn), std::ios::binary);
        if (file) {
            try {
                json data = json::parse(file);

                /* validate schema version */
                int schemaVersion = data[JSON_KEY_SCHEMA_VERSION];
                if (schemaVersion == JSON_CURRENT_SCHEMA_VERSION) {
                    std::string name = data[JSON_KEY_NAME];
                    json colors = data[JSON_KEY_COLORS];
                    static json unset;

                    /* actually read the theme values! */
                    this->background.Set(colors.value(JSON_KEY_COLOR_BACKGROUND, unset));
                    this->foreground.Set(colors.value(JSON_KEY_COLOR_FOREGROUND, unset));
                    this->importantFrame.Set(colors.value(JSON_KEY_COLOR_FRAME_IMPORTANT, unset));
                    this->textFocused.Set(colors.value(JSON_KEY_COLOR_TEXT_FOCUSED, unset));
                    this->textActive.Set(colors.value(JSON_KEY_COLOR_TEXT_ACTIVE, unset));
                    this->textDisabled.Set(colors.value(JSON_KEY_COLOR_TEXT_DISABLED, unset));
                    this->textHidden.Set(colors.value(JSON_KEY_COLOR_TEXT_HIDDEN, unset));
                    this->textWarning.Set(colors.value(JSON_KEY_COLOR_TEXT_WARNING, unset));
                    this->textError.Set(colors.value(JSON_KEY_COLOR_TEXT_ERROR, unset));
                    this->overlayBackground.Set(colors.value(JSON_KEY_COLOR_OVERLAY_BACKGROUND, unset));
                    this->overlayForeground.Set(colors.value(JSON_KEY_COLOR_OVERLAY_FOREGROUND, unset));
                    this->overlayBorder.Set(colors.value(JSON_KEY_COLOR_OVERLAY_BORDER, unset));
                    this->overlayFocusedFrame.Set(colors.value(JSON_KEY_COLOR_OVERLAY_FOCUSED_BORDER, unset));
                    this->overlayFocusedText.Set(colors.value(JSON_KEY_COLOR_OVERLAY_FOCUSED_TEXT, unset));
                    this->shortcutsBackground.Set(colors.value(JSON_KEY_COLOR_SHORTCUTS_BACKGROUND, unset));
                    this->shortcutsForeground.Set(colors.value(JSON_KEY_COLOR_SHORTCUTS_FOREGROUND, unset));
                    this->focusedShortcutsBackground.Set(colors.value(JSON_KEY_COLOR_SHORTCUTS_BACKGROUND_FOCUSED, unset));
                    this->focusedShortcutsForeground.Set(colors.value(JSON_KEY_COLOR_SHORTCUTS_FOREGROUND_FOCUSED, unset));
                    this->buttonBackgroundNormal.Set(colors.value(JSON_KEY_COLOR_BUTTON_BACKGROUND_NORMAL, unset));
                    this->buttonForegroundNormal.Set(colors.value(JSON_KEY_COLOR_BUTTON_FOREGROUND_NORMAL, unset));
                    this->buttonBackgroundActive.Set(colors.value(JSON_KEY_COLOR_BUTTON_BACKGROUND_ACTIVE, unset));
                    this->buttonForegroundActive.Set(colors.value(JSON_KEY_COLOR_BUTTON_FOREGROUND_ACTIVE, unset));
                    this->headerBackground.Set(colors.value(JSON_KEY_COLOR_HEADER_BACKGROUND, unset));
                    this->headerForeground.Set(colors.value(JSON_KEY_COLOR_HEADER_FOREGROUND, unset));
                    this->footerBackground.Set(colors.value(JSON_KEY_COLOR_FOOTER_BACKGROUND, unset));
                    this->footerForeground.Set(colors.value(JSON_KEY_COLOR_FOOTER_FOREGROUND, unset));
                    this->bannerBackground.Set(colors.value(JSON_KEY_COLOR_BANNER_BACKGROUND, unset));
                    this->bannerForeground.Set(colors.value(JSON_KEY_COLOR_BANNER_FOREGROUND, unset));
                    this->listHeaderBackground.Set(colors.value(JSON_KEY_COLOR_LIST_HEADER_BACKGROUND, unset));
                    this->listHeaderForeground.Set(colors.value(JSON_KEY_COLOR_LIST_HEADER_FOREGROUND, unset));
                    this->listHeaderHighlightedBackground.Set(colors.value(JSON_KEY_COLOR_LIST_HEADER_HIGHLIGHTED_BACKGROUND, unset));
                    this->listHeaderHighlightedForeground.Set(colors.value(JSON_KEY_COLOR_LIST_HEADER_HIGHLIGHTED_FOREGROUND, unset));
                    this->listHighlightedBackground.Set(colors.value(JSON_KEY_COLOR_LIST_ITEM_HIGHLIGHTED_BACKGROUND, unset));
                    this->listHighlightedForeground.Set(colors.value(JSON_KEY_COLOR_LIST_ITEM_HIGHLIGHTED_FOREGROUND, unset));
                    this->listUnfocusedBackground.Set(colors.value(JSON_KEY_COLOR_LIST_ITEM_HIGHLIGHTED_UNFOCUSED_BACKGROUND, unset));
                    this->listUnfocusedForeground.Set(colors.value(JSON_KEY_COLOR_LIST_ITEM_HIGHLIGHTED_UNFOCUSED_FOREGROUND, unset));
                    this->listActiveBackground.Set(colors.value(JSON_KEY_COLOR_LIST_ITEM_ACTIVE_BACKGROUND, unset));
                    this->listActiveForeground.Set(colors.value(JSON_KEY_COLOR_LIST_ITEM_ACTIVE_FOREGROUND, unset));
                    this->listActiveHighlightedBackground.Set(colors.value(JSON_KEY_COLOR_LIST_ITEM_ACTIVE_HIGHLIGHTED_BACKGROUND, unset));
                    this->listActiveHighlightedForeground.Set(colors.value(JSON_KEY_COLOR_LIST_ITEM_ACTIVE_HIGHLIGHTED_FOREGROUND, unset));

                    /* these ones require special logic because they were renamed and we
                    may need to load them by their original names. */
                    auto keyWithFallback = [](nlohmann::json& json, const std::string& key, const std::string& fallback) -> std::string {
                        return json.find(key) != json.end() ? key : fallback;
                    };

                    const std::string focusedFrameKey =
                        keyWithFallback(colors, JSON_KEY_COLOR_FRAME_FOCUSED, "focused_border");

                    this->focusedFrame.Set(colors.value(focusedFrameKey, unset));

                    /* finalize */

                    this->fn = fn;
                    this->name = data.value("name", "unnamed");

                    success = true;
                }
            }
            catch (...) {
            }
        }

        return success;
    }

    /* initializes all of the color pairs from the specified colors, then applies them
    to the current session! */
    void Apply(Colors::Mode mode, Colors::BgType bgType) {
#if defined(WIN32) && !defined(PDCURSES_WINCON)
#if defined(PDCURSES_WINGUI) && defined(PDC_WINGUI_ACRYLIC)
        const bool requestedAcrylic = bgType == Colors::Inherit;
#endif
        bgType = Colors::Theme;
#endif
        bool transparent = (bgType == Colors::BgType::Inherit);
        int backgroundId = transparent ? -1 : background.Id(mode, -1);
#if defined(PDCURSES_WINGUI) && defined(PDC_WINGUI_ACRYLIC)
        PDC_set_window_acrylic(requestedAcrylic, backgroundId < 0 ? COLOR_BLACK : backgroundId);
#endif
        int foregroundId = foreground.Id(mode, -1);

        /* main */
        init_pair(Color::ContentColorDefault, foregroundId, backgroundId);
        /* the terminal can tint its first 16 colors. the color cube starts
        with pure black, unless an RGB theme has repurposed that slot. */
        init_pair(Color::BlackBackground, foregroundId, mode == Colors::Palette ? 16 : COLOR_BLACK);
        init_pair(Color::FrameDefault, foregroundId, backgroundId);
        init_pair(Color::FrameFocused, focusedFrame.Id(mode, COLOR_RED), backgroundId);
        init_pair(Color::FrameImportant, importantFrame.Id(mode, COLOR_BLUE), backgroundId);

        /* text */
        init_pair(Color::TextDefault, foregroundId, backgroundId);
        init_pair(Color::TextDisabled, textDisabled.Id(mode, -1), backgroundId);
        init_pair(Color::TextFocused, textFocused.Id(mode, COLOR_RED), backgroundId);
        init_pair(Color::TextActive, textActive.Id(mode, COLOR_GREEN), backgroundId);
        init_pair(Color::TextWarning, textWarning.Id(mode, COLOR_YELLOW), backgroundId);
        init_pair(Color::TextError, textError.Id(mode, COLOR_RED), backgroundId);
        init_pair(Color::TextHidden, textHidden.Id(mode, COLOR_BLACK), backgroundId);

        /* overlay */
        int overlayBgId = overlayBackground.Id(mode, -1);
        init_pair(Color::OverlayFrame, overlayBorder.Id(mode, COLOR_BLUE), overlayBgId);
        init_pair(Color::OverlayContent, overlayForeground.Id(mode, -1), overlayBgId);
        init_pair(Color::OverlayTextInputFrame, overlayFocusedFrame.Id(mode, COLOR_RED), overlayBgId);
        init_pair(Color::OverlayTextFocused, overlayFocusedText.Id(mode, COLOR_RED), overlayBgId);
        init_pair(Color::OverlayListFrame, foregroundId, overlayBgId);
        init_pair(Color::OverlayListFrameFocused, focusedFrame.Id(mode, COLOR_RED), overlayBgId);

        /* shortcuts */
        const int shortcutsBgId = shortcutsBackground.Id(mode, -1);
        init_pair(Color::ShortcutRowDefault, shortcutsForeground.Id(mode, COLOR_YELLOW), shortcutsBgId);

        init_pair(
            Color::ShortcutRowFocused,
            focusedShortcutsForeground.Id(mode, COLOR_WHITE),
            focusedShortcutsBackground.Id(mode, COLOR_RED));

        /* buttons */
        init_pair(
            Color::ButtonDefault,
            buttonForegroundNormal.Id(mode, COLOR_BLACK),
            buttonBackgroundNormal.Id(mode, COLOR_YELLOW));

        init_pair(
            Color::ButtonHighlighted,
            buttonForegroundActive.Id(mode, COLOR_BLACK),
            buttonBackgroundActive.Id(mode, COLOR_GREEN));

        /* tabs */
        init_pair(Color::LibraryTab, foregroundId, shortcutsBgId);
        init_pair(Color::LibraryTabSelected, textWarning.Id(mode, COLOR_YELLOW), shortcutsBgId);
        init_pair(Color::LibraryTabFocused, textFocused.Id(mode, COLOR_RED), shortcutsBgId);
        init_pair(Color::LibraryTabConnected, textActive.Id(mode, COLOR_GREEN), shortcutsBgId);
        init_pair(Color::LibraryTabDisconnected, textError.Id(mode, COLOR_RED), shortcutsBgId);

        /* header */
        init_pair(
            Color::Header,
            headerForeground.Id(mode, COLOR_WHITE),
            transparent ? -1 : headerBackground.Id(mode, -1));

        /* footer */
        init_pair(
            Color::Footer,
            footerForeground.Id(mode, COLOR_BLACK),
            footerBackground.Id(mode, COLOR_BLUE));

        /* banner */
        init_pair(
            Color::Banner,
            bannerForeground.Id(mode, COLOR_BLACK),
            bannerBackground.Id(mode, COLOR_YELLOW));

        /* list items */
        init_pair(
            Color::ListItemHeader,
            listHeaderForeground.Id(mode, COLOR_GREEN),
            listHeaderBackground.Id(mode, -1));

        init_pair(
            Color::ListItemHeaderHighlighted,
            listHeaderHighlightedForeground.Id(mode, -1),
            listHeaderHighlightedBackground.Id(mode, COLOR_GREEN));

        init_pair(
            Color::ListItemSelected,
            listActiveForeground.Id(mode, COLOR_YELLOW),
            listActiveBackground.Id(mode, COLOR_BLACK));

        init_pair(
            Color::ListItemHighlighted,
            listHighlightedForeground.Id(mode, COLOR_BLACK),
            listHighlightedBackground.Id(mode, COLOR_GREEN));

        init_pair(
            Color::ListItemHighlightedUnfocused,
            listUnfocusedForeground.Id(mode, COLOR_WHITE),
            listUnfocusedBackground.Id(mode, COLOR_BLACK));

        init_pair(
            Color::ListItemHighlightedSelected,
            listActiveHighlightedForeground.Id(mode, COLOR_BLACK),
            listActiveHighlightedBackground.Id(mode, COLOR_YELLOW));

        init_pair(
            Color::ListItemError,
            textError.Id(mode, COLOR_RED),
            listHighlightedBackground.Id(mode, COLOR_GREEN));
    }

    std::string name;
    std::string fn;

    /* main */
    ThemeColor background;
    ThemeColor foreground;
    ThemeColor focusedFrame;
    ThemeColor importantFrame;

    /* text */
    ThemeColor textFocused;
    ThemeColor textActive;
    ThemeColor textDisabled;
    ThemeColor textHidden;
    ThemeColor textWarning;
    ThemeColor textError;

    /* overlay */
    ThemeColor overlayBackground;
    ThemeColor overlayForeground;
    ThemeColor overlayBorder;
    ThemeColor overlayFocusedFrame;
    ThemeColor overlayFocusedText;

    /* shortcut bar */
    ThemeColor shortcutsBackground;
    ThemeColor shortcutsForeground;
    ThemeColor focusedShortcutsBackground;
    ThemeColor focusedShortcutsForeground;

    /* buttons */
    ThemeColor buttonBackgroundNormal;
    ThemeColor buttonForegroundNormal;
    ThemeColor buttonBackgroundActive;
    ThemeColor buttonForegroundActive;

    /* header */
    ThemeColor headerBackground;
    ThemeColor headerForeground;

    /* footer */
    ThemeColor footerBackground;
    ThemeColor footerForeground;

    /* banner */
    ThemeColor bannerBackground;
    ThemeColor bannerForeground;

    /* listview */
    ThemeColor listHeaderBackground;
    ThemeColor listHeaderForeground;
    ThemeColor listHeaderHighlightedBackground;
    ThemeColor listHeaderHighlightedForeground;
    ThemeColor listHighlightedBackground;
    ThemeColor listHighlightedForeground;
    ThemeColor listUnfocusedBackground;
    ThemeColor listUnfocusedForeground;
    ThemeColor listActiveForeground;
    ThemeColor listActiveBackground;
    ThemeColor listActiveHighlightedBackground;
    ThemeColor listActiveHighlightedForeground;
};

/* some terminals report custom colors are supported, and also
don't error when calling init_color(), but don't actually work. */

static const std::set<std::string> kTrueColorTerminalBacklist = { "vscode" };

static std::string terminalEnvironment(const char* name) {
#ifdef WIN32
    char* value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || !value) {
        return {};
    }
    std::string result(value);
    free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

static bool canChangeColors() {
    const std::string term = terminalEnvironment("TERM_PROGRAM");
    if (!term.empty()) {
        if (kTrueColorTerminalBacklist.find(term) != kTrueColorTerminalBacklist.end()) {
            return false;
        }
        if (term == "Apple_Terminal") {
            const std::string termVer = terminalEnvironment("TERM_PROGRAM_VERSION");
            if (!termVer.empty()) {
                /* note that older versions of Terminal.app don't support
                true color mode. however, I recently tested with 433 and
                it works fine! versions older than 433 may work as well,
                but it's untested */
                if (atoi(termVer.c_str()) >= 433) {
                    return true;
                }
            }
            return false;
        }
    }
    return !!can_change_color();
}

Colors::Colors() {
}

static std::string lastTheme = "default";
static Theme theme;
static std::vector<Theme> themes;
static Colors::Mode colorMode = Colors::Basic;
static Colors::BgType bgType = Colors::Theme;

static void indexThemes(const std::string& directory) {
    fs::path colorPath(musik::core::sdk::fs::pathFromUtf8(directory));
    if (fs::exists(colorPath)) {
        fs::directory_iterator end;
        for (fs::directory_iterator file(colorPath); file != end; file++) {
            const fs::path& p = file->path();

            if (p.has_extension() && p.extension() == ".json") {
                std::string fn = musik::core::sdk::fs::pathToUtf8(p.filename());
                Theme theme;
                if (theme.LoadFromFile(directory + "/" + fn)) {
                   ::themes.push_back(theme);
                }
            }
        }
    }
}

static void indexThemes() {
    if (!::themes.size()) {
        ::themes.push_back(Theme()); /* default */

#ifdef WIN32
        indexThemes(musik::core::api::ReadPath(MC_PATH_APPLICATION) + "/resources/tui/themes/");
#else
        indexThemes(musik::core::api::ReadPath(MC_PATH_APPLICATION) + "/themes/");
#endif
        indexThemes(musik::core::api::ReadPath(MC_PATH_DATA) + "/themes/");

        std::sort(
            ::themes.begin(),
            ::themes.end(),
            [](const Theme& a, const Theme& b) -> bool {
                return a.name < b.name;
            });
    }
}

int Colors::PaletteIndex(uint32_t rgb) {
    /* cache the nearest fixed color per five-bit channel triplet. skip slots
    used by a custom RGB theme when the user has enabled one. */
    static uint8_t indices[2][32 * 32 * 32] {};
    const bool custom = ::colorMode == Colors::RGB;
    const int red = (rgb >> 19) & 31;
    const int green = (rgb >> 11) & 31;
    const int blue = (rgb >> 3) & 31;
    auto& index = indices[custom][(red << 10) | (green << 5) | blue];
    if (!index) {
        index = closestPaletteColor(
            red * 255 / 31, green * 255 / 31, blue * 255 / 31, custom ? THEME_COLOR_LAST + 1 : 16);
    }
    return index;
}

void Colors::Init(Colors::Mode mode, Colors::BgType bgType) {
    start_color();
    use_default_colors();

    ::colorMode = Colors::Basic;
    ::bgType = bgType;

    /* both palette and RGB themes can reference the full 256-color palette. */
    if (mode != Colors::Basic && COLORS >= 256) {
        if (mode == Colors::RGB && canChangeColors()) {
            ::colorMode = Colors::RGB;
        }
        else {
            ::colorMode = Colors::Palette;
        }
    }

    SetTheme(::lastTheme);
}

void Colors::SetTheme(const std::string& name) {
    indexThemes();
    for (auto& t : ::themes) {
        if (name == t.name) {
            ::lastTheme = name;
            t.Apply(::colorMode, ::bgType);
        }
    }
}

std::vector<std::string> Colors::ListThemes() {
    indexThemes();
    std::vector<std::string> names;
    for (auto& t : ::themes) {
        names.push_back(t.name);
    }
    return names;
}
