#ifndef MUSIKCORE_LOCALE_HPP
#define MUSIKCORE_LOCALE_HPP

#include <musikcore/detail/string.hpp>
#include <musikcore/locale.h>

#include <string>
#include <string_view>
#include <vector>

namespace musik { namespace core { namespace api {

    /** @addtogroup cpp_utilities
     * @{
     */

    /**
     * Load locale resources from the supplied directory and restore the selected locale.
     * @thread_any
     */
    inline mc_result LoadLocales(std::string_view directory) {
        if (detail::hasEmbeddedNull(directory)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return mc_locale_load(std::string(directory).c_str());
    }

    /**
     * Return copies of the available locale names.
     * @thread_any
     */
    inline std::vector<std::string> ReadLocales() {
        std::vector<std::string> locales;
        mc_locale_list([](void* data, const char* text) {
            static_cast<std::vector<std::string>*>(data)->emplace_back(text);
        }, &locales);
        return locales;
    }

    /**
     * Return the current locale name.
     * @thread_any
     */
    inline std::string ReadSelectedLocale() {
        std::string locale;
        mc_locale_read_selected([](void* data, const char* text) {
            static_cast<std::string*>(data)->assign(text);
        }, &locale);
        return locale;
    }

    /**
     * Choose a loaded locale by name. An unknown name returns MC_ERROR_NOT_FOUND.
     * @thread_any
     */
    inline mc_result SelectLocale(std::string_view locale) {
        if (detail::hasEmbeddedNull(locale)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return mc_locale_select(std::string(locale).c_str());
    }

    /**
     * Look up text in the selected locale, then the default locale. Return the key when no
     * translation is available.
     * @thread_any
     */
    inline std::string Translate(std::string_view key) {
        std::string text;
        if (detail::hasEmbeddedNull(key)) {
            return std::string(key);
        }
        if (mc_locale_translate(std::string(key).c_str(), [](void* data, const char* translation) {
            static_cast<std::string*>(data)->assign(translation);
        }, &text) != MC_OK)
        {
            return std::string(key);
        }
        return text;
    }

    /**
     * Read a locale-specific integer or return the supplied fallback.
     * @thread_any
     */
    inline int32_t LocaleInteger(std::string_view key, int32_t fallback) {
        if (detail::hasEmbeddedNull(key)) {
            return fallback;
        }
        int32_t value = fallback;
        mc_locale_read_integer(std::string(key).c_str(), &value);
        return value;
    }

    /** @} */
} } }

#endif
