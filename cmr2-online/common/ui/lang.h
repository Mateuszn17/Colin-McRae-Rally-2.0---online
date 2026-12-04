// Interface language of the CMR2 Online programs (server window, updater,
// "server address" window in the game): Polish or English.
//
// Default: Polish when the Windows display language is Polish, English for any
// other. The programs let the user change it (and remember the choice).
//
// Usage: Tr(L"po polsku", L"in English") returns the text for the current
// language; the narrow overload is for UTF-8 strings.
#pragma once

#include <cstdlib>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cmr2 {

enum class Lang { Polish, English };

inline Lang SystemLang()
{
#ifdef _WIN32
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_POLISH ? Lang::Polish : Lang::English;
#else
    const char *env = std::getenv("LANG");
    return env && env[0] == 'p' && env[1] == 'l' ? Lang::Polish : Lang::English;
#endif
}

inline Lang &CurrentLangRef()
{
    static Lang lang = SystemLang();
    return lang;
}

inline Lang CurrentLang()
{
    return CurrentLangRef();
}

inline void SetLang(Lang lang)
{
    CurrentLangRef() = lang;
}

// "pl" / "en"; anything else (empty, "auto") = the system language.
inline Lang LangFromCode(const std::string &code)
{
    if (code == "pl" || code == "PL")
        return Lang::Polish;
    if (code == "en" || code == "EN")
        return Lang::English;
    return SystemLang();
}

inline const char *LangCode(Lang lang)
{
    return lang == Lang::Polish ? "pl" : "en";
}

inline const wchar_t *Tr(const wchar_t *polish, const wchar_t *english)
{
    return CurrentLang() == Lang::English ? english : polish;
}

inline const char *Tr(const char *polish, const char *english)
{
    return CurrentLang() == Lang::English ? english : polish;
}

} // namespace cmr2
