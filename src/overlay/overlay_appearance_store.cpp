#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_appearance_store.h"

#include <windows.h>
#include <algorithm>

namespace refix::overlay::ui {
namespace {

constexpr const wchar_t* kSection = L"Appearance";
constexpr int kAbsent = -1000;   // GetPrivateProfileInt default that no stored percentage can equal

std::string Narrow(const wchar_t* text) {
    std::string out;
    for (const wchar_t* c = text; *c && *c < 128; ++c) out += (char)*c;
    return out;
}

std::string ReadText(const std::wstring& ini, const wchar_t* key, int cap) {
    std::wstring buf((size_t)cap, L'\0');
    GetPrivateProfileStringW(kSection, key, L"", &buf[0], (DWORD)cap, ini.c_str());
    return Narrow(buf.c_str());
}

// Colours are stored as RRGGBB text; empty or malformed means "the style's own".
uint32_t ReadColor(const std::wstring& ini, const wchar_t* key) {
    uint32_t rgba = 0;
    return ParseHex(ReadText(ini, key, 16), rgba) ? rgba : 0;
}

void WriteText(const std::wstring& ini, const wchar_t* key, const std::string& text) {
    WritePrivateProfileStringW(kSection, key, std::wstring(text.begin(), text.end()).c_str(), ini.c_str());
}

int ReadPercent(const std::wstring& ini, const wchar_t* key) {
    const int v = (int)GetPrivateProfileIntW(kSection, key, kAbsent, ini.c_str());
    return v == kAbsent ? kAbsent : std::clamp(v, 0, 100);
}

// Old scale (default 60 backdrop / 100 card, alpha = style base x slider) to the current one, keeping the same look.
int MigrateBackdrop(int b) { return b <= 60 ? (int)(b * 70 / 60.0 + 0.5) : (int)(70 + (b - 60) * 0.75 + 0.5); }
int MigrateCard(int c) { return (int)(c * 0.85 + 0.5); }

} // namespace

Appearance LoadAppearance(const std::wstring& ini) {
    Appearance a;
    a.style = std::max(0, StyleIndexFromSaved(ReadText(ini, L"Style", 48).c_str()));
    const int legacy = ReadPercent(ini, L"Opacity");
    const int backdrop = ReadPercent(ini, L"BackdropOpacity"), card = ReadPercent(ini, L"CardOpacity");
    const bool oldScale = GetPrivateProfileIntW(kSection, L"OpacityScale", 1, ini.c_str()) < kOpacityScaleVersion;
    const int bd = backdrop != kAbsent ? backdrop : legacy, cd = card != kAbsent ? card : legacy;
    a.backdropOpacity = bd == kAbsent ? kDefaultBackdropOpacity : oldScale ? MigrateBackdrop(bd) : bd;
    a.cardOpacity = cd == kAbsent ? kDefaultCardOpacity : oldScale ? MigrateCard(cd) : cd;
    const std::string anim = ReadText(ini, L"Animations", 8);
    a.animated = anim.empty() || anim == "1" || _stricmp(anim.c_str(), "true") == 0;
    a.primary = ReadColor(ini, L"Primary");
    a.secondary = ReadColor(ini, L"Secondary");
    return Sanitize(a);
}

void SaveAppearance(const std::wstring& ini, const Appearance& in) {
    const Appearance a = Sanitize(in);
    WriteText(ini, L"Style", StyleId(a.style));
    WriteText(ini, L"BackdropOpacity", std::to_string(a.backdropOpacity));
    WriteText(ini, L"CardOpacity", std::to_string(a.cardOpacity));
    WriteText(ini, L"OpacityScale", std::to_string(kOpacityScaleVersion));
    WriteText(ini, L"Animations", a.animated ? "1" : "0");
    WriteText(ini, L"Primary", a.primary ? FormatHex(a.primary) : std::string());
    WriteText(ini, L"Secondary", a.secondary ? FormatHex(a.secondary) : std::string());
    WritePrivateProfileStringW(kSection, L"Opacity", nullptr, ini.c_str());   // the old single key is superseded
}

} // namespace refix::overlay::ui
