// See overlay_ui_blu.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_ui_blu.h"
#include "blu_activation.h"
#include "blu_license.h"
#include "overlay_i18n.h"
#include "overlay_theme.h"

#include <cstdio>
#include <ctime>
#include <string>

namespace refix::overlay {
namespace {

bool g_requested = false;

std::string Date(long long unixSeconds) {
    const time_t t = (time_t)unixSeconds;
    tm local{};
    char out[16] = "-";
    if (localtime_s(&local, &t) == 0) strftime(out, sizeof(out), "%Y-%m-%d", &local);
    return out;
}

void Paragraph(ImU32 color, const char* text) {
    ImGui::PushTextWrapPos(0.0f);
    ui::TextColored(color, text);
    ImGui::PopTextWrapPos();
}

const char* ErrorText(blu::Error e) {
    switch (e) {
    case blu::Error::None: return i18n::T("BLU is active on this PC. Thank you!", "BLU está activo en este PC. ¡Gracias!");
    case blu::Error::BadCode: return i18n::T("That is not a BLU code. It looks like BLU-XXXX-XXXX-XXXX-XXXX.",
                                             "Eso no es un código BLU. Tiene la forma BLU-XXXX-XXXX-XXXX-XXXX.");
    case blu::Error::UnknownCode: return i18n::T("This code does not exist. Check it and try again.", "Este código no existe. Revísalo e inténtalo otra vez.");
    case blu::Error::SlotLost: return i18n::T("This code is already used on 2 other PCs. Activate it here to replace the oldest one.",
                                              "Este código ya se usa en 2 PC. Actívalo aquí para reemplazar el más antiguo.");
    case blu::Error::Expired: return i18n::T("This code's membership has ended. Renew it on the web.", "La membresía de este código terminó. Renuévala en la web.");
    case blu::Error::Revoked: return i18n::T("This code was revoked. If you think this is a mistake, contact support.", "Este código fue revocado. Si crees que es un error, contacta con soporte.");
    case blu::Error::Network: return i18n::T("The BLU server cannot be reached. Check your connection.",
                                             "No se puede contactar con el servidor BLU. Revisa tu conexión.");
    default: return i18n::T("Activation failed. Try again later.", "La activación falló. Inténtalo más tarde.");
    }
}

} // namespace

void RequestBlu() { g_requested = true; }

bool TakeBluRequest() {
    const bool r = g_requested;
    g_requested = false;
    return r;
}

void DrawBluBadge(ImDrawList* dl, ImVec2 topRight) {
    ImFont* font = ui::F().caption;
    const float size = font->FontSize * 0.82f;
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0, "BLU");
    const ImVec2 pad(ui::S(6), ui::S(2));
    const ImVec2 mn(topRight.x - ts.x - pad.x * 2, topRight.y), mx(topRight.x, topRight.y + ts.y + pad.y * 2);
    dl->AddRectFilled(mn, mx, IM_COL32(37, 99, 235, 255), (mx.y - mn.y) * 0.5f);
    dl->AddText(font, size, ImVec2(mn.x + pad.x, mn.y + pad.y), IM_COL32(255, 255, 255, 255), "BLU");
}

bool DrawBluSection() {
    static char s_code[64] = {};
    static std::string s_message;
    static bool s_failed = false;
    blu::Error result;
    if (blu::PollActivation(result)) {
        s_message = ErrorText(result);
        s_failed = result != blu::Error::None;
        if (!s_failed) s_code[0] = 0;
    }
    const blu::Status status = blu::State();
    const bool member = status == blu::Status::Active;

    ImGui::PushFont(ui::F().strong);
    switch (status) {
    case blu::Status::Active:
    {
        const int days = blu::DaysLeft((long long)time(nullptr), blu::Expires());
        char line[128];
        std::snprintf(line, sizeof(line), i18n::T("BLU active — %d days left", "BLU activo — quedan %d días"), days);
        ui::TextColored(ui::color::Accent, line);
        break;
    }
    case blu::Status::Expired:
        if (blu::SlotLost()) {
            ui::TextColored(ui::color::Danger, i18n::T("This code was activated on another PC; enter it again to get BLU back here.",
                                                       "Esta clave se activó en otro PC; vuelve a introducirla para recuperar BLU aquí"));
            break;
        }
        ui::TextColored(ui::color::Danger, i18n::T("Your BLU token ended. Connect to the internet to renew it, or renew your membership.", "Tu licencia BLU terminó. Conéctate a internet para renovarla, o renueva tu membresía."));
        break;
    case blu::Status::WrongDevice:
        ui::TextColored(ui::color::Danger, i18n::T("This licence belongs to another PC. Activate your code here to move it.",
                                                   "Esta licencia es de otro PC. Activa tu código aquí para moverla."));
        break;
    case blu::Status::ClockWrong:
        ui::TextColored(ui::color::Danger, i18n::T("The PC's date is wrong. Fix it to use BLU.", "La fecha del PC está mal. Corrígela para usar BLU."));
        break;
    case blu::Status::Invalid:
        ui::TextColored(ui::color::Danger, i18n::T("The saved licence is not valid. Activate your code again.",
                                                   "La licencia guardada no es válida. Activa tu código otra vez."));
        break;
    default:
        if (blu::DropReason() != blu::Error::None) {   // the server just removed the licence
            ui::TextColored(ui::color::Danger, ErrorText(blu::DropReason()));
            break;
        }
        ImGui::TextUnformatted(i18n::T("You are not a BLU member.", "No eres miembro BLU."));
        break;
    }
    ImGui::PopFont();
    if (member) {
        char info[160];
        std::snprintf(info, sizeof(info), i18n::T("Valid until %s - devices %d/2. Renew on the web before it ends; time adds up.",
                                                  "Válido hasta %s - dispositivos %d/2. Renueva en la web antes de que termine; el tiempo se suma."),
                      Date(blu::Expires()).c_str(), blu::SlotsUsed());
        Paragraph(ui::color::Muted, info);
    }
    ImGui::Dummy(ImVec2(0, ui::S(4)));
    Paragraph(ui::color::Muted, i18n::T("BLU unlocks every style, your own colours and all the extra sound packs: from 5 USD, one year, 2 PCs. "
                                        "The Classic style, opacity, the Soft sounds and your own sound packs are always free.",
                                        "BLU desbloquea todos los estilos, tus propios colores y todos los paquetes de sonidos extra: desde 5 USD, un año, 2 PC. "
                                        "El estilo Clásico, la opacidad, el sonido Suave y tus paquetes personalizados son siempre gratis."));
    ImGui::Dummy(ImVec2(0, ui::S(8)));
    bool openStore = false;
    if (ui::PrimaryButton(member ? i18n::T("Renew on the web", "Renovar en la web") : i18n::T("Get BLU (from 5 USD)", "Conseguir BLU (desde 5 USD)")))
        openStore = true;
    if (member) {
        ImGui::SameLine(0, ui::S(10));
        if (ui::SecondaryButton(i18n::T("Copy my code", "Copiar mi código"))) ImGui::SetClipboardText(blu::SavedCode().c_str());
    }

    ImGui::Dummy(ImVec2(0, ui::S(14)));
    ImGui::PushFont(ui::F().strong);
    ImGui::TextUnformatted(i18n::T("Activate a code", "Activar un código"));
    ImGui::PopFont();
    ImGui::SetNextItemWidth(ui::S(300));
    const bool enter = ImGui::InputTextWithHint("##blucode", "BLU-XXXX-XXXX-XXXX-XXXX", s_code, sizeof(s_code),
                                                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsUppercase);
    ImGui::SameLine(0, ui::S(10));
    if (ui::SecondaryButton(i18n::T("Paste", "Pegar"))) {
        const char* clip = ImGui::GetClipboardText();
        std::snprintf(s_code, sizeof(s_code), "%s", clip ? clip : "");
    }
    ImGui::SameLine(0, ui::S(10));
    const bool busy = blu::Activating();
    if ((ui::PrimaryButton(busy ? i18n::T("Activating...", "Activando...") : i18n::T("Activate", "Activar"), ImVec2(0, 0), !busy && s_code[0]) ||
         enter) && !busy && s_code[0]) {
        s_message.clear();
        blu::BeginActivation(s_code);
    }
    if (!s_message.empty()) Paragraph(s_failed ? ui::color::Danger : ui::color::Accent, s_message.c_str());

    ImGui::Dummy(ImVec2(0, ui::S(14)));
    ImGui::PushFont(ui::F().caption);
    Paragraph(ui::color::Faint, i18n::T("Privacy: no account. Activating sends only your code and an anonymous fingerprint of this PC; after that "
                                        "the licence is checked on your PC and renewed online by itself. A code works on 2 PCs; "
                                        "activating a third replaces the oldest.",
                                        "Privacidad: sin cuenta. Al activar solo se envían tu código y una huella anónima de este PC; después la "
                                        "licencia se comprueba en tu PC y se renueva sola por internet. Un código sirve en 2 PC; "
                                        "activar un tercero reemplaza el más antiguo."));
    ImGui::PopFont();

    // BLU+: announced, not for sale yet.
    ImGui::Dummy(ImVec2(0, ui::S(14)));
    ImGui::BeginDisabled();
    ImGui::PushFont(ui::F().strong);
    ImGui::TextUnformatted(i18n::T("BLU+  (coming soon)", "BLU+  (Próximamente)"));
    ImGui::PopFont();
    Paragraph(ui::color::Muted, i18n::T("Built-in testing tools.", "Herramientas de testing integradas."));
    ImGui::EndDisabled();
    return openStore;
}

} // namespace refix::overlay
