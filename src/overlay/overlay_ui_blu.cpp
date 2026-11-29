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
    case blu::Error::BadCode: return i18n::T("That is not a BLU code. It looks like BLU-XXXXX-XXXXX-XXXXX-XXXXX.",
                                             "Eso no es un código BLU. Tiene la forma BLU-XXXXX-XXXXX-XXXXX-XXXXX.");
    case blu::Error::UnknownCode: return i18n::T("This code does not exist. Check it and try again.", "Este código no existe. Revísalo e inténtalo otra vez.");
    case blu::Error::TransferLimit: return i18n::T("This code was already moved to another PC twice this year.",
                                                   "Este código ya se movió a otro PC dos veces este año.");
    case blu::Error::TransferWait: return i18n::T("This code changed PC recently. It can move again 30 days after the last move.",
                                                  "Este código cambió de PC hace poco. Puede moverse otra vez 30 días después del último cambio.");
    case blu::Error::Expired: return i18n::T("This code's year has ended.", "El año de este código ya terminó.");
    case blu::Error::Revoked: return i18n::T("This code was cancelled (refunded payment).", "Este código fue anulado (pago reembolsado).");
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
        ui::TextColored(ui::color::Accent, (std::string(i18n::T("BLU member until ", "Miembro BLU hasta el ")) + Date(blu::Expires())).c_str());
        break;
    case blu::Status::Expired:
        ui::TextColored(ui::color::Danger, i18n::T("Your BLU year has ended.", "Tu año BLU ha terminado."));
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
        ImGui::TextUnformatted(i18n::T("You are not a BLU member.", "No eres miembro BLU."));
        break;
    }
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(4)));
    Paragraph(ui::color::Muted, i18n::T("BLU unlocks every style, your own colours and all the extra sound packs: 5 USD, one year, one PC. "
                                        "The Classic style, opacity, the Soft sounds and your own sound packs are always free.",
                                        "BLU desbloquea todos los estilos, tus propios colores y todos los paquetes de sonidos extra: 5 USD, un año, un PC. "
                                        "El estilo Clásico, la opacidad, el sonido Suave y tus paquetes personalizados son siempre gratis."));
    ImGui::Dummy(ImVec2(0, ui::S(8)));
    bool openStore = false;
    if (ui::PrimaryButton(member ? i18n::T("Renew on the web", "Renovar en la web") : i18n::T("Get BLU (5 USD)", "Conseguir BLU (5 USD)")))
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
    const bool enter = ImGui::InputTextWithHint("##blucode", "BLU-XXXXX-XXXXX-XXXXX-XXXXX", s_code, sizeof(s_code),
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
                                        "the licence is checked on your PC, without contacting any server. You can move the code to another PC "
                                        "twice a year.",
                                        "Privacidad: sin cuenta. Al activar solo se envían tu código y una huella anónima de este PC; después la "
                                        "licencia se comprueba en tu PC, sin contactar ningún servidor. Puedes mover el código a otro PC dos veces "
                                        "al año."));
    ImGui::PopFont();
    return openStore;
}

} // namespace refix::overlay
