// Profile editor importers: a picture file, the Steam account signed in on this PC, or a profile another
// ReFix game of this PC already uses (all of them live in %APPDATA%\ReFix).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_app.h"
#include "avatar_image.h"
#include "overlay_i18n.h"
#include "overlay_text.h"
#include "profile_sync.h"
#include "refix_overlay.h"
#include "../refix_wine.h"
#if REFIX_STEAM_LINK
#include "../steam_link/steam_link.h"
#endif

#include <shobjidl.h>
#include <shlobj.h>
#include <algorithm>
#include <cstring>

namespace refix::overlay {
using i18n::T;
namespace {

// Folder or file chosen in the shell picker, empty when cancelled.
std::wstring PickPath(bool folders, const wchar_t* title, std::string& error) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        error = T("Could not open the file picker.", "No se pudo abrir el selector de archivos.");
        return L"";
    }
    if (!folders) {
        const COMDLG_FILTERSPEC types[] = {
            { i18n::TW(L"Images", L"Imágenes"), L"*.png;*.jpg;*.jpeg;*.jfif;*.bmp;*.gif;*.tif;*.tiff;*.ico;*.webp;*.heic;*.heif" },
            { i18n::TW(L"All files", L"Todos los archivos"), L"*.*" },
        };
        dlg->SetFileTypes(2, types);
    }
    dlg->SetTitle(title);
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (folders ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
    std::wstring path;
    if (SUCCEEDED(dlg->Show(host::Window()))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                path = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return path;
}

} // namespace

std::wstring PickFolder(const wchar_t* title, std::string& error) { return PickPath(true, title, error); }

std::wstring PickProfileFile(bool save, const wchar_t* title, const std::wstring& suggested, std::string& error) {
    IFileDialog* dlg = nullptr;
    const HRESULT hr = save ? CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS((IFileSaveDialog**)&dlg))
                            : CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS((IFileOpenDialog**)&dlg));
    if (FAILED(hr)) {
        error = T("Could not open the file picker.", "No se pudo abrir el selector de archivos.");
        return L"";
    }
    const COMDLG_FILTERSPEC types[] = { { i18n::TW(L"ReFix profile", L"Perfil de ReFix"), L"*.rfxp" } };
    dlg->SetFileTypes(1, types);
    dlg->SetDefaultExtension(L"rfxp");
    dlg->SetTitle(title);
    if (save && !suggested.empty()) dlg->SetFileName(suggested.c_str());
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST));
    std::wstring path;
    if (SUCCEEDED(dlg->Show(host::Window()))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                path = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return path;
}

std::wstring PickIniFile(bool save, const wchar_t* title, const std::wstring& suggested,
                         const std::wstring& initialDir, std::string& error) {
    IFileDialog* dlg = nullptr;
    const HRESULT hr = save ? CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS((IFileSaveDialog**)&dlg))
                            : CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS((IFileOpenDialog**)&dlg));
    if (FAILED(hr)) {
        error = T("Could not open the file picker.", "No se pudo abrir el selector de archivos.");
        return L"";
    }
    const COMDLG_FILTERSPEC types[] = {
        { i18n::TW(L"ReFix configuration (.ini)", L"Configuración de ReFix (.ini)"), L"*.ini" },
        { i18n::TW(L"All files", L"Todos los archivos"), L"*.*" },
    };
    dlg->SetFileTypes(2, types);
    dlg->SetDefaultExtension(L"ini");
    dlg->SetTitle(title);
    if (save && !suggested.empty()) dlg->SetFileName(suggested.c_str());
    if (!initialDir.empty()) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(initialDir.c_str(), nullptr, IID_PPV_ARGS(&folder))) && folder) {
            dlg->SetFolder(folder);
            folder->Release();
        }
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST));
    std::wstring path;
    if (SUCCEEDED(dlg->Show(host::Window()))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                path = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return path;
}

void App::ImportImage() {
    editor_.error.clear();
    editor_.info.clear();
    const std::wstring path =
        PickPath(false, i18n::TW(L"Choose a picture for your avatar", L"Elige una imagen para tu avatar"), editor_.error);
    if (path.empty()) return;   // cancelled
    std::wstring err;
    if (!image::ImportAvatar(path, EditorTempAvatarPath(), err)) {
        editor_.error = ToUtf8(err);
        return;
    }
    editor_.custom = true;
    editor_.imagePath = EditorTempAvatarPath();
    editor_.imageVersion = NextEditorImageSerial();
    editor_.info = T("Picture ready: it was cropped to a square.", "Imagen lista: se ha recortado en cuadrado.");
}

namespace {

struct ImportCardItem {
    bool isExistingProfile = false;
    bool enabled = true;
    std::wstring profileId;
    uint64_t steamId = 0;
    std::wstring name;
    std::string subtitle;
    ImU32 subtitleColor = ui::color::Accent;
    std::wstring avatarPath;
    int stockAvatar = 0;
    bool isSteam = false;
};

std::string ProfileOriginLabel(const Profile& p, bool steamFallback) {
    std::wstring from;
    for (const GameUse& g : p.games) {
        if (g.key == p.originGame) from = g.name;
    }
    if (from.empty() && !p.games.empty()) from = p.games.front().name;
    if (from.empty()) {
        return steamFallback ? T("Steam profile", "Perfil de Steam") : T("Another game", "Otro juego");
    }
    const std::string more = p.games.size() > 1 ? " +" + std::to_string(p.games.size() - 1) : "";
    return ToUtf8(from) + more;
}

template <typename AvatarFn>
int DrawProfileGridModal(const char* popupId, const char* title, const char* subtitle,
                         const std::vector<ImportCardItem>& items, const std::string& emptyMessage,
                         AvatarFn&& avatarForItem) {
    constexpr float kWidth = 640.0f, kCardH = 150.0f, kGap = 12.0f;
    constexpr int kColumns = 3;
    const ImVec2 vp = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(vp.x * 0.5f, vp.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(ui::S(kWidth), vp.x - ui::S(24)), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(24), ui::S(22)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui::S(8));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ui::color::Popup);
    const bool open = ImGui::BeginPopupModal(popupId, nullptr,
                                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                 ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (!open) return -1;
    ui::WindowDecor();

    const ui::Fonts& f = ui::F();
    ImGui::PushFont(f.heading);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    ImGui::PushFont(f.caption);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
    ui::TextColored(ui::color::Muted, subtitle);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(10)));

    const float avail = ImGui::GetContentRegionAvail().x;
    int pickedIdx = -1;

    if (items.empty()) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 cardMin = ImGui::GetCursorScreenPos();
        const float pad = ui::S(14);
        dl->ChannelsSplit(2);
        dl->ChannelsSetCurrent(1);
        ImGui::SetCursorScreenPos(ImVec2(cardMin.x + pad, cardMin.y + pad));
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(cardMin.x + avail - pad);
        ImGui::PushFont(f.strong);
        ui::TextColored(ui::color::Text, emptyMessage.empty()
                                             ? T("Nothing available to import.", "No hay elementos disponibles para importar.")
                                             : emptyMessage.c_str());
        ImGui::PopFont();
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        const ImVec2 cardMax(cardMin.x + avail, ImGui::GetItemRectMax().y + pad);
        dl->ChannelsSetCurrent(0);
        ui::DrawElement(dl, cardMin, cardMax, ui::color::Row, ui::S(8));
        dl->AddRect(cardMin, cardMax, ui::color::Border, ui::S(8), 0, 1.0f);
        dl->ChannelsMerge();
        ImGui::SetCursorScreenPos(ImVec2(cardMin.x, cardMax.y));
    } else {
        const float gap = ui::S(kGap), cardH = ui::S(kCardH);
        const int rows = std::max(1, ((int)items.size() + kColumns - 1) / kColumns);
        const float totalH = rows * (cardH + gap) - gap;
        const float gridH = std::min(totalH, vp.y * 0.6f);
        const bool hasScroll = totalH > gridH;
        const float contentW = avail - (hasScroll ? ImGui::GetStyle().ScrollbarSize + ui::S(6) : 0.0f);
        const float cardW = (contentW - gap * (kColumns - 1)) / kColumns;
        std::string childId = std::string(popupId) + "_grid";
        ImGui::BeginChild(childId.c_str(), ImVec2(avail, gridH), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        for (int i = 0; i < (int)items.size(); ++i) {
            const ImportCardItem& item = items[i];
            const ImVec2 p0(origin.x + (i % kColumns) * (cardW + gap), origin.y + (i / kColumns) * (cardH + gap));
            const ImVec2 p1(p0.x + cardW, p0.y + cardH);
            ImGui::SetCursorScreenPos(p0);
            ImGui::PushID(i);
            if (ui::Clicked(ui::NavButton("##card", ImVec2(cardW, cardH))) && item.enabled) pickedIdx = i;
            const bool hover = ImGui::IsItemHovered() || ImGui::IsItemFocused();
            ImGui::PopID();
            if (ImGui::IsItemHovered() && item.enabled) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const ImU32 fill = (hover && item.enabled) ? ui::color::RowHover : ui::color::Row;
            dl->AddRectFilled(p0, p1, fill, ui::S(14));
            if (hover && item.enabled) dl->AddRect(p0, p1, ui::Fade(ui::color::Accent, 0.7f), ui::S(14), 0, ui::S(1.5f));
            else dl->AddRect(p0, p1, ui::color::Border, ui::S(14), 0, 1.0f);
            const ImVec2 ac(p0.x + cardW * 0.5f, p0.y + ui::S(18 + 34));
            ui::DrawAvatar(dl, ac, ui::S(34), avatarForItem(item));
            ImGui::PushFont(f.strong);
            const std::string name = ui::Ellipsize(ToUtf8(item.name), cardW - ui::S(20));
            const ImVec2 ns = ImGui::CalcTextSize(name.c_str());
            ImGui::PopFont();
            dl->AddText(f.strong, f.strong->FontSize, ImVec2(ac.x - ns.x * 0.5f, p0.y + ui::S(98)),
                        item.enabled ? ui::color::Text : ui::color::Muted, name.c_str());
            ImGui::PushFont(f.caption);
            const std::string sub = ui::Ellipsize(item.subtitle, cardW - ui::S(20));
            const ImVec2 os = ImGui::CalcTextSize(sub.c_str());
            ImGui::PopFont();
            dl->AddText(f.caption, f.caption->FontSize,
                        ImVec2(ac.x - os.x * 0.5f, p0.y + ui::S(98) + f.strong->FontSize + ui::S(4)),
                        item.enabled ? item.subtitleColor : ui::color::Muted, sub.c_str());
        }
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + rows * (cardH + gap) - gap));
        ImGui::Dummy(ImVec2(contentW, 0));
        ImGui::EndChild();
    }

    ImGui::Dummy(ImVec2(0, ui::S(10)));
    const float bw = ui::S(140);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - bw);
    const bool cancel = ui::SecondaryButton(T("Cancel", "Cancelar"), ImVec2(bw, ui::S(40))) ||
                        ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
    if (cancel || pickedIdx >= 0) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return pickedIdx;
}

} // namespace

void App::ImportFromSteam() {
    editor_.error.clear();
    editor_.info.clear();
#if REFIX_STEAM_LINK
    if (ReFixIsWine() && steamlink::GetState() == steamlink::State::Off) {
        steamlink::Enable();
        editor_.info = T("Connecting to Steam. Try importing again once connected.",
                         "Conectando a Steam. Intenta importar de nuevo cuando se conecte.");
        return;
    }
    steamImportRequested_ = true;
#endif
}

void App::DrawSteamImportPopup() {
#if !REFIX_STEAM_LINK
    steamImportRequested_ = false;
    return;
#else
    static std::vector<ImportCardItem> s_items;
    static std::string s_emptyMsg;
    if (steamImportRequested_) {
        steamImportRequested_ = false;
        s_items.clear();
        s_emptyMsg.clear();

        auto hasSteamId = [&](uint64_t sid) {
            return std::any_of(s_items.begin(), s_items.end(), [&](const ImportCardItem& c) { return c.steamId == sid; });
        };

        // 1. Existing Steam profiles created across ReFix games on this PC.
        for (const Profile& p : allProfiles_) {
            if (!profiles::IsSteamProfile(p)) continue;
            const bool usedHere = profiles::UsedIn(p, profiles::GameKey());
            ImportCardItem item;
            item.isExistingProfile = true;
            item.profileId = p.id;
            item.steamId = p.steamId;
            item.name = p.name;
            item.stockAvatar = p.stockAvatar;
            item.isSteam = true;
            item.enabled = !editor_.creating || !usedHere;
            item.subtitle = (!item.enabled)
                                ? std::string(T("Already in this game", "Ya en este juego"))
                                : ProfileOriginLabel(p, true);
            item.subtitleColor = ui::color::Accent;
            s_items.push_back(std::move(item));
        }

        // 2. Signed-in Steam session + remembered local Steam accounts (deduplicated against ReFix Steam profiles).
        std::wstring sessionErr;
        const std::optional<SteamSession> activeSession = profiles::ReadSteamSession(sessionErr);
        auto addSession = [&](const SteamSession& s, bool active) {
            if (s.steamId == 0 || hasSteamId(s.steamId)) return;
            const bool usedHere = std::any_of(allProfiles_.begin(), allProfiles_.end(), [&](const Profile& p) {
                return p.steamId == s.steamId && profiles::UsedIn(p, profiles::GameKey());
            });
            ImportCardItem item;
            item.isExistingProfile = false;
            item.steamId = s.steamId;
            item.name = s.name;
            item.avatarPath = s.avatarPath;
            item.stockAvatar = (int)(s.steamId % (uint64_t)ui::StockCount());
            item.isSteam = true;
            item.enabled = !editor_.creating || !usedHere;
            item.subtitle = (!item.enabled)
                                ? std::string(T("Already in this game", "Ya en este juego"))
                                : (active ? std::string(T("Signed in on Steam", "Sesión activa en Steam"))
                                          : std::string(T("Steam account", "Cuenta de Steam")));
            item.subtitleColor = active ? ui::color::SteamOnline : ui::color::Muted;
            s_items.push_back(std::move(item));
        };
        if (activeSession) addSession(*activeSession, true);
        for (const SteamSession& acc : profiles::ReadSteamAccounts()) {
            addSession(acc, activeSession && activeSession->steamId == acc.steamId);
        }

        if (s_items.empty()) {
            s_emptyMsg = !sessionErr.empty()
                             ? ToUtf8(sessionErr)
                             : std::string(T("No Steam profiles or accounts were found on this PC.",
                                             "No se encontraron perfiles ni cuentas de Steam en este PC."));
        }
        ImGui::OpenPopup("##importsteam");
    }
    if (!ImGui::IsPopupOpen("##importsteam")) return;

    const char* title = T("Import from Steam", "Importar desde Steam");
    const char* subtitle = editor_.creating
                               ? T("Pick a Steam profile you already imported in another game or a Steam account on this PC.",
                                   "Elige un perfil de Steam ya importado en otro juego o una cuenta de Steam de este PC.")
                               : T("Pick a Steam profile or Steam account to copy its name and avatar.",
                                   "Elige un perfil o cuenta de Steam para copiar su nombre y avatar.");

    const int picked = DrawProfileGridModal("##importsteam", title, subtitle, s_items, s_emptyMsg, [&](const ImportCardItem& item) {
        if (item.isExistingProfile) {
            auto it = std::find_if(allProfiles_.begin(), allProfiles_.end(), [&](const Profile& p) { return p.id == item.profileId; });
            if (it != allProfiles_.end()) return ProfileAvatar(*it);
        }
        ui::AvatarRef a;
        a.stock = item.stockAvatar;
        a.steam = true;
        if (!item.avatarPath.empty()) {
            const std::string key = "sc:" + std::to_string(item.steamId);
            const std::wstring path = item.avatarPath;
            a.texture = host::Texture(key, [path](image::Rgba& img) { return image::LoadFile(path, img); });
        }
        return a;
    });

    if (picked < 0 || picked >= (int)s_items.size()) return;
    const ImportCardItem& c = s_items[picked];
    if (c.isExistingProfile && editor_.creating) {
        ImportProfile(c.profileId);
        return;
    }

    strncpy_s(editor_.name, ToUtf8(c.name.substr(0, kMaxNameChars)).c_str(), _TRUNCATE);
    if (editor_.creating) {
        editor_.steamId = c.steamId;
        editor_.steamIdFromSteam = true;
    }
    bool avatar = false;
    std::wstring srcAvatar = c.avatarPath;
    if (c.isExistingProfile) {
        auto it = std::find_if(allProfiles_.begin(), allProfiles_.end(), [&](const Profile& p) { return p.id == c.profileId; });
        if (it != allProfiles_.end() && it->customAvatar) srcAvatar = profiles::AvatarPath(it->id);
        else if (it != allProfiles_.end()) {
            editor_.custom = false;
            editor_.stock = it->stockAvatar;
        }
    }
    if (!srcAvatar.empty()) {
        std::wstring imgErr;
        avatar = image::ImportAvatar(srcAvatar, EditorTempAvatarPath(), imgErr);
        if (avatar) {
            editor_.custom = true;
            editor_.imagePath = EditorTempAvatarPath();
            editor_.imageVersion = NextEditorImageSerial();
        }
    }
    if (editor_.creating)
        editor_.info = avatar ? T("Imported your Steam name, avatar and SteamID.", "Importados tu nombre, tu avatar y tu SteamID de Steam.")
                              : T("Imported your Steam name and SteamID (Steam has no cached avatar).",
                                  "Importados tu nombre y tu SteamID (Steam no tiene tu avatar en caché).");
    else
        editor_.info = avatar ? T("Imported Steam name and avatar.", "Importados el nombre y el avatar de Steam.")
                              : T("Imported Steam name.", "Importado el nombre de Steam.");
#endif
}

// "Import from another game": non-Steam profiles on this PC that this game does not list yet.
void App::DrawImportPopup() {
    if (importRequested_) {
        ImGui::OpenPopup("##importprofile");
        importRequested_ = false;
    }
    if (!ImGui::IsPopupOpen("##importprofile")) return;

    const std::vector<Profile> others = profiles::FromOtherGames(allProfiles_, profiles::GameKey());
    std::vector<ImportCardItem> items;
    items.reserve(others.size());
    for (const Profile& p : others) {
        ImportCardItem item;
        item.isExistingProfile = true;
        item.profileId = p.id;
        item.steamId = p.steamId;
        item.name = p.name;
        item.subtitle = ProfileOriginLabel(p, false);
        item.subtitleColor = ui::color::Accent;
        item.stockAvatar = p.stockAvatar;
        items.push_back(std::move(item));
    }

    const int picked = DrawProfileGridModal(
        "##importprofile",
        T("Import a profile from another game", "Importar un perfil de otro juego"),
        T("It is the same player in both games: same name, picture and SteamID.",
          "Es el mismo jugador en los dos juegos: mismo nombre, imagen y SteamID."),
        items,
        T("Your other ReFix games have no local profiles to import.",
          "Tus otros juegos con ReFix no tienen perfiles locales para importar."),
        [&](const ImportCardItem& item) {
            auto it = std::find_if(others.begin(), others.end(), [&](const Profile& p) { return p.id == item.profileId; });
            return it != others.end() ? ProfileAvatar(*it) : ui::AvatarRef{};
        });
    if (picked >= 0 && picked < (int)items.size()) ImportProfile(items[picked].profileId);
}

std::string FormatSavedTime(uint64_t ticks) {
    if (ticks == 0) return {};
    FILETIME ft;
    ft.dwLowDateTime = (DWORD)(ticks & 0xFFFFFFFFULL);
    ft.dwHighDateTime = (DWORD)(ticks >> 32);
    FILETIME localFt;
    SYSTEMTIME st;
    if (!FileTimeToLocalFileTime(&ft, &localFt) || !FileTimeToSystemTime(&localFt, &st)) return {};
    char buf[32];
    snprintf(buf, sizeof(buf), "%02u/%02u/%04u %02u:%02u", st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute);
    return buf;
}

void App::DrawCloudImportModal() {
    auto& items = sync::GetCloudImportItems();
    const bool activeData = !sync::HasConflict() && !sync::HasCompareModal() && sync::HasCloudImportModal() && !items.empty();
    static bool s_pendingConfirm = false;
    static bool s_pendingDismiss = false;
    ui::ModalAnim& anim = ui::AnimFor("##cloud_import_modal");

    if (!activeData) {
        anim.Reset();
        s_pendingConfirm = false;
        s_pendingDismiss = false;
        return;
    }

    if (!ImGui::IsPopupOpen("##cloud_import_modal")) {
        if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) && !ImGui::IsPopupOpen("##settings")) return;
        anim.Reset();
        anim.Open();
        s_pendingConfirm = false;
        s_pendingDismiss = false;
        ImGui::OpenPopup("##cloud_import_modal");
    }

    const bool exitFinished = anim.Step(GetTickCount64());
    if (anim.Animating()) host::Wake();
    if (exitFinished) {
        if (ImGui::IsPopupOpen("##cloud_import_modal")) {
            const ImVec2 vp = ImGui::GetIO().DisplaySize;
            ImGui::SetNextWindowPos(ImVec2(vp.x * 0.5f, vp.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.0f);
            const bool open = ImGui::BeginPopupModal("##cloud_import_modal", nullptr,
                                                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize);
            ImGui::PopStyleVar();
            if (open) {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        }
        anim.Reset();
        if (s_pendingConfirm) {
            s_pendingConfirm = false;
            sync::ConfirmCloudImport(items);
        } else {
            s_pendingDismiss = false;
            sync::DismissCloudImport();
        }
        return;
    }

    bool anyConflict = false;
    for (const auto& item : items) {
        if (item.hasLocalMatch) {
            anyConflict = true;
            break;
        }
    }

    const ImVec2 vp = ImGui::GetIO().DisplaySize;
    const float targetW = anyConflict ? 980.0f : 820.0f;
    const float kCardH = anyConflict ? 344.0f : 226.0f;
    constexpr float kGap = 14.0f;
    const int columns = anyConflict ? (items.size() <= 2 ? std::max(1, (int)items.size()) : 3) : 3;

    auto formatPlaytime = [](uint64_t sec) -> std::string {
        if (sec == 0) return "";
        const uint64_t mins = sec / 60;
        const uint64_t hrs = mins / 60;
        if (hrs > 0) return std::to_string(hrs) + "h " + std::to_string(mins % 60) + "m";
        if (mins > 0) return std::to_string(mins) + "m";
        return std::to_string(sec) + "s";
    };
    auto formatDelta = [](int delta) -> std::string {
        if (delta > 0) return "+" + std::to_string(delta);
        return std::to_string(delta);
    };

    struct Seg { std::string text; ImU32 col; };
    auto drawCenteredSegments = [&](ImDrawList* drawList, ImFont* font, float cx, float y, float maxW, const std::vector<Seg>& segs) {
        if (segs.empty()) return;
        float totalW = 0.0f;
        std::vector<float> ws;
        ws.reserve(segs.size());
        for (const auto& s : segs) {
            float w = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, s.text.c_str()).x;
            ws.push_back(w);
            totalW += w;
        }
        if (totalW > maxW) {
            std::string combined;
            for (const auto& s : segs) combined += s.text;
            std::string ell = ui::Ellipsize(combined, maxW);
            float w = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, ell.c_str()).x;
            drawList->AddText(font, font->FontSize, ImVec2(cx - w * 0.5f, y), segs[0].col, ell.c_str());
            return;
        }
        float x = cx - totalW * 0.5f;
        for (size_t idx = 0; idx < segs.size(); ++idx) {
            drawList->AddText(font, font->FontSize, ImVec2(x, y), segs[idx].col, segs[idx].text.c_str());
            x += ws[idx];
        }
    };

    ImGui::SetNextWindowPos(ImVec2(vp.x * 0.5f, vp.y * 0.5f + anim.SlideY()), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(ui::S(targetW), vp.x - ui::S(24)), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, anim.Alpha());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(24), ui::S(20)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui::S(14));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ui::color::Popup);

    const bool open = ImGui::BeginPopupModal("##cloud_import_modal", nullptr,
                                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    if (!open) return;
    const bool disabledForExit = anim.closing;
    if (disabledForExit) ImGui::BeginDisabled();
    ui::WindowDecor();

    const ui::Fonts& f = ui::F();

    // Header
    ImGui::PushFont(f.heading);
    ui::TextColored(ui::color::Accent, ui::icon::Cloud);
    ImGui::SameLine();
    ImGui::TextUnformatted(T("Cloud Profiles Detected", "Perfiles detectados en la nube"));
    ImGui::PopFont();

    ImGui::PushFont(f.caption);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
    ui::TextColored(ui::color::Muted,
                    anyConflict
                        ? T("Select Cloud, Local, or Both to inspect each copy's contents and how it compares to the other version:",
                            "Elige Nube, Local o Ambos para ver qué contiene cada copia y su diferencia respecto a la otra versión:")
                        : T("Existing profiles were detected in your cloud sync. Select which profiles you want to import to this PC:",
                            "Se detectaron perfiles existentes en la nube. Selecciona cuáles deseas importar a este equipo:"));
    ImGui::PopTextWrapPos();
    ImGui::PopFont();

    ImGui::Dummy(ImVec2(0, ui::S(10)));

    // Grid of cards
    const float avail = ImGui::GetContentRegionAvail().x;
    const float gap = ui::S(kGap);
    const float cardH = ui::S(kCardH);
    const int rows = std::max(1, ((int)items.size() + columns - 1) / columns);
    const float totalH = rows * (cardH + gap) - gap;
    const float gridH = std::min(totalH, vp.y * 0.62f);
    const bool hasScroll = totalH > gridH;
    const float contentW = avail - (hasScroll ? ImGui::GetStyle().ScrollbarSize + ui::S(6) : 0.0f);
    const float cardW = (contentW - gap * (columns - 1)) / columns;

    ImGui::BeginChild("##cloudgrid", ImVec2(avail, gridH), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    ImDrawList* childDl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();

    for (int i = 0; i < (int)items.size(); ++i) {
        auto& item = items[i];
        const ImVec2 p0(origin.x + (i % columns) * (cardW + gap), origin.y + (i / columns) * (cardH + gap));
        const ImVec2 p1(p0.x + cardW, p0.y + cardH);

        ImGui::PushID(i);

        // Card background & border
        const bool cardHovered = ImGui::IsMouseHoveringRect(p0, p1);
        ui::DrawElement(childDl, p0, p1, item.selected ? ui::color::AccentSoft : (cardHovered ? ui::color::RowHover : ui::color::Row), ui::S(14));
        if (item.selected) {
            childDl->AddRect(p0, p1, ui::color::Accent, ui::S(14), 0, ui::S(1.5f));
        } else if (cardHovered) {
            childDl->AddRect(p0, p1, ui::Fade(ui::color::Accent, 0.5f), ui::S(14), 0, ui::S(1.0f));
        } else {
            childDl->AddRect(p0, p1, ui::color::Border, ui::S(14), 0, 1.0f);
        }

        // Top-right toggle check circle (click to include/skip)
        const ImVec2 checkC(p1.x - ui::S(18), p0.y + ui::S(18));
        ImGui::SetCursorScreenPos(ImVec2(checkC.x - ui::S(12), checkC.y - ui::S(12)));
        if (ImGui::InvisibleButton("##chk", ImVec2(ui::S(24), ui::S(24)))) {
            item.selected = !item.selected;
        }
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

        if (item.selected) {
            childDl->AddCircleFilled(checkC, ui::S(10), ui::color::Accent, 24);
            childDl->AddText(f.caption, f.caption->FontSize, ImVec2(checkC.x - ui::S(6), checkC.y - ui::S(7)), ui::color::AccentInk, ui::icon::Check);
        } else {
            childDl->AddCircle(checkC, ui::S(10), ui::color::Muted, 24, ui::S(1.5f));
        }

        // Avatar (real custom avatar from package if present)
        const ImVec2 ac(p0.x + cardW * 0.5f, p0.y + ui::S(14 + 24));
        ui::AvatarRef av;
        av.stock = item.stockAvatar;
        av.steam = (item.steamId != 0);
        if (item.customAvatar && !item.avatarBytes.empty()) {
            const std::string texKey = "cloud_av:" + ToUtf8(item.file);
            const std::vector<uint8_t> bytes = item.avatarBytes;
            av.texture = host::Texture(texKey, [bytes](image::Rgba& img) {
                return image::DecodeMemory(bytes.data(), bytes.size(), img, 184);
            });
        }
        ui::DrawAvatar(childDl, ac, ui::S(24), av);

        // Name
        ImGui::PushFont(f.strong);
        const std::string name = ui::Ellipsize(ToUtf8(item.name), cardW - ui::S(20));
        const ImVec2 ns = ImGui::CalcTextSize(name.c_str());
        ImGui::PopFont();
        childDl->AddText(f.strong, f.strong->FontSize, ImVec2(ac.x - ns.x * 0.5f, p0.y + ui::S(68)), ui::color::Text, name.c_str());

        // Origin game display
        ImGui::PushFont(f.caption);
        const float lineH = f.caption->FontSize + ui::S(3);
        const float maxTextW = cardW - ui::S(20);
        std::string disp = ui::Ellipsize(item.originDisplay, maxTextW);
        const ImVec2 ds = ImGui::CalcTextSize(disp.c_str());
        float curY = p0.y + ui::S(68) + f.strong->FontSize + ui::S(2);
        childDl->AddText(f.caption, f.caption->FontSize, ImVec2(ac.x - ds.x * 0.5f, curY),
                         item.hasCurrentGame ? ui::color::Accent : ui::color::Muted, disp.c_str());
        curY += lineH + ui::S(4);

        if (item.hasLocalMatch) {
            // 3-way selector pills right above the dynamic preview box
            struct ChoiceOpt {
                sync::CloudImportAction act;
                const char* label;
            } opts[] = {
                { sync::CloudImportAction::UseCloud, T("Cloud", "Nube") },
                { sync::CloudImportAction::UseLocal, T("Local", "Local") },
                { sync::CloudImportAction::KeepBoth, T("Both", "Ambos") },
            };
            const float boxPad = ui::S(10);
            const float pillGap = ui::S(5);
            const float pillW = (cardW - boxPad * 2 - pillGap * 2) / 3.0f;
            const float pillH = ui::S(28);
            for (int k = 0; k < 3; ++k) {
                const ImVec2 b0(p0.x + boxPad + k * (pillW + pillGap), curY);
                const ImVec2 b1(b0.x + pillW, b0.y + pillH);
                ImGui::SetCursorScreenPos(b0);
                ImGui::PushID(k + 100);
                if (ImGui::InvisibleButton("##opt", ImVec2(pillW, pillH))) {
                    item.action = opts[k].act;
                    item.selected = true;
                }
                const bool bHov = ImGui::IsItemHovered();
                if (bHov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::PopID();

                const bool activeOpt = item.selected && (item.action == opts[k].act);
                const ImU32 bg = activeOpt ? ui::color::Accent : (bHov ? ui::color::RowHover : ui::color::Panel);
                const ImU32 fg = activeOpt ? ui::color::AccentInk : ui::color::Text;
                childDl->AddRectFilled(b0, b1, bg, ui::S(7));
                if (!activeOpt) childDl->AddRect(b0, b1, ui::color::Border, ui::S(7), 0, 1.0f);
                const ImVec2 ts = ImGui::CalcTextSize(opts[k].label);
                childDl->AddText(f.caption, f.caption->FontSize,
                                 ImVec2(b0.x + (pillW - ts.x) * 0.5f, b0.y + (pillH - f.caption->FontSize) * 0.5f),
                                 fg, opts[k].label);
            }
            curY += pillH + ui::S(8);

            // Preview box for the currently chosen action + clear delta vs the other version
            const ImVec2 pv0(p0.x + boxPad, curY);
            const ImVec2 pv1(p1.x - boxPad, p1.y - ui::S(10));
            const bool isLocal = (item.action == sync::CloudImportAction::UseLocal);
            const bool isCloud = (item.action == sync::CloudImportAction::UseCloud);
            const ImU32 pvBorder = isCloud ? ui::Fade(ui::color::Invite, 0.55f) : ui::Fade(ui::color::Accent, 0.45f);
            childDl->AddRectFilled(pv0, pv1, ui::color::PanelRaised, ui::S(10));
            childDl->AddRect(pv0, pv1, pvBorder, ui::S(10), 0, 1.0f);

            const float px = pv0.x + ui::S(10);
            const float pr = pv1.x - ui::S(10);
            const float pw = std::max(ui::S(60), pr - px);
            float py = pv0.y + ui::S(9);

            auto drawLR = [&](const std::string& lStr, ImU32 lCol, const std::string& rStr, ImU32 rCol) {
                const float rW = rStr.empty() ? 0.0f : f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, 0, rStr.c_str()).x;
                const std::string lFit = ui::Ellipsize(lStr, std::max(ui::S(30), pw - (rW > 0 ? rW + ui::S(8) : 0.0f)));
                childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), lCol, lFit.c_str());
                if (!rStr.empty()) {
                    childDl->AddText(f.caption, f.caption->FontSize, ImVec2(pr - rW, py), rCol, rStr.c_str());
                }
                py += lineH;
            };

            auto formatPlaytimeLine = [&](uint64_t gameSec, uint64_t totalSec) -> std::string {
                const std::string gp = formatPlaytime(gameSec);
                const std::string tp = formatPlaytime(totalSec);
                if (!gp.empty()) {
                    return std::string(T("This game: ", "Este juego: ")) + gp +
                           (tp.empty() ? "" : (" \xC2\xB7 " + std::string(T("Total: ", "Total: ")) + tp));
                }
                if (!tp.empty()) {
                    return std::string(T("Profile total: ", "Total del perfil: ")) + tp;
                }
                return T("Playtime: No record", "Tiempo: Sin registro");
            };

            if (isLocal || isCloud) {
                const auto& shown = isLocal ? item.localSummary : item.cloudSummary;
                const auto& other = isLocal ? item.cloudSummary : item.localSummary;
                const uint64_t savedAt = isLocal ? item.localSavedAt : item.cloudSavedAt;
                const uint64_t ptTotal = isLocal ? item.localPlaytimeSeconds : item.playtimeSeconds;
                const uint64_t ptGame = isLocal ? item.localCurrentGamePlaytimeSeconds : item.currentGamePlaytimeSeconds;

                const std::string head = isLocal ? T("LOCAL COPY", "COPIA LOCAL") : T("CLOUD COPY", "COPIA EN LA NUBE");
                const ImU32 headCol = isLocal ? ui::color::Accent : ui::color::Invite;
                const std::string dt = FormatSavedTime(savedAt);
                drawLR(head, headCol, dt.empty() ? T("Unknown date", "Fecha desconocida") : dt, ui::color::Muted);

                // Saves & achievements of chosen version
                std::string contents = std::to_string(shown.totalSaves) +
                                       (shown.totalSaves == 1 ? T(" save", " partida") : T(" saves", " partidas"));
                if (shown.currentGameSaves > 0) {
                    contents += " (" + std::to_string(shown.currentGameSaves) + T(" here", " aquí") + ")";
                }
                contents += " \xC2\xB7 " + std::to_string(shown.totalAchievements) +
                            (shown.totalAchievements == 1 ? T(" ach", " logro") : T(" ach", " logros"));
                if (shown.currentGameAchievements > 0) {
                    contents += " (" + std::to_string(shown.currentGameAchievements) + ")";
                }
                childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), ui::color::Text,
                                 ui::Ellipsize(contents, pw).c_str());
                py += lineH;

                // Playtime (explicitly distinguishing game vs profile total)
                childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), ui::color::Muted,
                                 ui::Ellipsize(formatPlaytimeLine(ptGame, ptTotal), pw).c_str());
                py += lineH;

                // Extra data
                if (shown.otherDataCount > 0) {
                    std::string extra = "+ " + std::to_string(shown.otherDataCount) +
                                        (shown.otherDataCount == 1 ? T(" stat/data item", " stat/dato") : T(" stats & data", " stats y datos"));
                    childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), ui::color::Muted,
                                     ui::Ellipsize(extra, pw).c_str());
                } else {
                    childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), ui::color::Muted,
                                     T("No extra stats/inventory items", "Sin stats ni datos extra"));
                }
                py += lineH + ui::S(2);

                // Divider before delta strip
                childDl->AddLine(ImVec2(px, py), ImVec2(pr, py), ui::color::Border);
                py += ui::S(6);

                // Comparison delta indicator relative to the OTHER version
                const int dSaves = shown.totalSaves - other.totalSaves;
                const int dAch = shown.totalAchievements - other.totalAchievements;
                const int uniqueOther = isLocal ? item.diff.filesOnlyCloud : item.diff.filesOnlyLocal;
                const char* otherLbl = isLocal ? T("vs Cloud: ", "vs Nube: ") : T("vs Local: ", "vs Local: ");
                std::string deltaStr = std::string(otherLbl) + formatDelta(dSaves) + T(" saves, ", " part, ") +
                                       formatDelta(dAch) + T(" ach", " logros");
                if (item.diff.filesModified > 0) {
                    deltaStr += " \xC2\xB7 " + std::to_string(item.diff.filesModified) + T(" mod", " mod");
                }
                if (uniqueOther > 0) {
                    deltaStr += isLocal
                        ? (" \xC2\xB7 " + std::to_string(uniqueOther) + T(" cloud-only", " solo nube"))
                        : (" \xC2\xB7 " + std::to_string(uniqueOther) + T(" local-only", " solo local"));
                }
                const bool losesProgress = (dSaves < 0 || dAch < 0 || uniqueOther > 0);
                const ImU32 deltaCol = losesProgress
                    ? ((dSaves < 0 || dAch < 0) ? ui::color::Danger : ui::color::SyncPending)
                    : ui::color::SyncOk;
                childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), deltaCol, deltaStr.c_str(), nullptr, pw);
            } else {
                // KeepBoth preview
                drawLR(T("KEEP BOTH COPIES", "CONSERVAR AMBAS"), ui::color::Accent, "", ui::color::Muted);

                char localLine[160];
                snprintf(localLine, sizeof(localLine),
                         T("Local kept: %d saves \xC2\xB7 %d ach", "Local conservado: %d part \xC2\xB7 %d logros"),
                         item.localSummary.totalSaves, item.localSummary.totalAchievements);
                childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), ui::color::Text,
                                 ui::Ellipsize(localLine, pw).c_str());
                py += lineH;

                char cloudLine[160];
                snprintf(cloudLine, sizeof(cloudLine),
                         T("Cloud (+): %d saves \xC2\xB7 %d ach", "Nube (+): %d part \xC2\xB7 %d logros"),
                         item.cloudSummary.totalSaves, item.cloudSummary.totalAchievements);
                childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), ui::color::Invite,
                                 ui::Ellipsize(cloudLine, pw).c_str());
                py += lineH;

                std::string ptBoth = std::string(T("Profile total: Local ", "Total perfil: Local ")) +
                                     (formatPlaytime(item.localPlaytimeSeconds).empty() ? "0m" : formatPlaytime(item.localPlaytimeSeconds)) +
                                     T(" / Cloud ", " / Nube ") +
                                     (formatPlaytime(item.playtimeSeconds).empty() ? "0m" : formatPlaytime(item.playtimeSeconds));
                childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), ui::color::Muted,
                                 ui::Ellipsize(ptBoth, pw).c_str());
                py += lineH + ui::S(2);

                childDl->AddLine(ImVec2(px, py), ImVec2(pr, py), ui::color::Border);
                py += ui::S(6);
                childDl->AddText(f.caption, f.caption->FontSize, ImVec2(px, py), ui::color::SyncOk,
                                 T("Safe choice: adds '(Cloud)' without overwriting local.", "Opción segura: añade '(Cloud)' sin sobrescribir."),
                                 nullptr, pw);
            }
        } else {
            // Pure new profile import card
            const std::string cloudDate = FormatSavedTime(item.cloudSavedAt);
            std::string ptLine;
            const std::string gp = formatPlaytime(item.currentGamePlaytimeSeconds);
            const std::string tp = formatPlaytime(item.playtimeSeconds);
            if (!gp.empty()) ptLine = std::string(T("Game: ", "Juego: ")) + gp + " \xC2\xB7 ";
            else if (!tp.empty()) ptLine = std::string(T("Profile: ", "Perfil: ")) + tp + " \xC2\xB7 ";
            ptLine += std::string(T("Cloud: ", "Nube: ")) + (cloudDate.empty() ? T("Unknown", "Desconocida") : cloudDate);
            drawCenteredSegments(childDl, f.caption, ac.x, curY, maxTextW, { { ptLine, ui::color::Muted } });
            curY += lineH;

            std::vector<Seg> segs;
            segs.push_back({ std::to_string(item.totalSaves) + (item.totalSaves == 1 ? T(" save", " partida") : T(" saves", " partidas")), ui::color::Text });
            if (item.currentGameSaves > 0) {
                segs.push_back({ " (" + std::to_string(item.currentGameSaves) + ")", ui::color::Accent });
            }
            if (item.totalAchievements > 0) {
                segs.push_back({ " \xC2\xB7 " + std::to_string(item.totalAchievements) + (item.totalAchievements == 1 ? T(" ach", " logro") : T(" ach", " logros")), ui::color::Text });
                if (item.currentGameAchievements > 0) {
                    segs.push_back({ " (" + std::to_string(item.currentGameAchievements) + ")", ui::color::Accent });
                }
            }
            drawCenteredSegments(childDl, f.caption, ac.x, curY, maxTextW, segs);
            curY += lineH;

            if (item.otherDataCount > 0) {
                std::string extra = "+ " + std::to_string(item.otherDataCount) +
                                    (item.otherDataCount == 1 ? T(" other data", " otro dato") : T(" other data", " otros datos"));
                drawCenteredSegments(childDl, f.caption, ac.x, curY, maxTextW, { { extra, ui::color::Muted } });
            }

            // Clicking the non-conflict card body toggles selection
            ImGui::SetCursorScreenPos(p0);
            if (ui::Clicked(ui::NavButton("##cloudcard", ImVec2(cardW, cardH)))) {
                item.selected = !item.selected;
                item.action = item.selected ? sync::CloudImportAction::ImportNew : sync::CloudImportAction::Skip;
            }
            if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        ImGui::PopFont();
        ImGui::PopID();
    }

    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + rows * (cardH + gap) - gap));
    ImGui::Dummy(ImVec2(contentW, 0));
    ImGui::EndChild();

    ImGui::Dummy(ImVec2(0, ui::S(12)));

    // Actions footer
    int selectedCount = 0;
    for (const auto& item : items) if (item.selected) ++selectedCount;

    const char* toggleAllText = (selectedCount == (int)items.size()) ?
        T("Deselect all", "Desmarcar todos") : T("Select all", "Seleccionar todos");
    if (ui::LinkButton(toggleAllText)) {
        const bool selectAll = (selectedCount != (int)items.size());
        for (auto& item : items) item.selected = selectAll;
    }

    ImGui::SameLine();
    const float btnGap = ui::S(10);
    const float totalBtnW = ui::S(190) + ui::S(110) + btnGap;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - totalBtnW);

    char impBuf[64];
    snprintf(impBuf, sizeof(impBuf), "%s (%d)",
             anyConflict ? T("Apply selected", "Aplicar seleccionados") : T("Import selected", "Importar seleccionados"),
             selectedCount);
    if (ui::PrimaryButton(impBuf, ImVec2(ui::S(190), ui::S(38)), !disabledForExit && selectedCount > 0) && !disabledForExit) {
        s_pendingConfirm = true;
        anim.BeginExit();
    }

    ImGui::SameLine(0, btnGap);
    if (!disabledForExit &&
        (ui::SecondaryButton(T("Cancel", "Cancelar"), ImVec2(ui::S(110), ui::S(38))) ||
         ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
        s_pendingDismiss = true;
        anim.BeginExit();
    }

    if (disabledForExit) {
        ImGui::EndDisabled();
    }
    ImGui::EndPopup();
}

} // namespace refix::overlay
