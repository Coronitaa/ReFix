#include "overlay_color_presets.h"

namespace refix::overlay::ui {

// primary + secondary; gradient = drawn as a two-colour gradient swatch and used where styles blend the pair.
const ColorPreset kColorPresets[] = {
    { "sunset", "Sunset", "Atardecer", Rgba(255, 138, 40), Rgba(255, 70, 150), true },
    { "ocean", "Ocean", "Oc\xC3\xA9" "ano", Rgba(20, 200, 190), Rgba(40, 110, 255), true },
    { "aurora", "Aurora", "Aurora", Rgba(60, 235, 150), Rgba(150, 100, 255), true },
    { "gold-black", "Gold & Black", "Oro y negro", Rgba(240, 190, 50), Rgba(30, 30, 34), false },
    { "blood-ash", "Blood & Ash", "Sangre y ceniza", Rgba(200, 24, 36), Rgba(120, 120, 126), false },
    { "mint-lilac", "Mint & Lilac", "Menta y lila", Rgba(120, 235, 190), Rgba(190, 160, 255), false },
    { "neon", "Neon", "Ne\xC3\xB3n", Rgba(255, 40, 210), Rgba(0, 235, 255), false },
    { "fire", "Fire", "Fuego", Rgba(235, 40, 30), Rgba(255, 210, 50), true },
    { "ice", "Ice", "Hielo", Rgba(225, 242, 255), Rgba(40, 200, 240), true },
    { "forest", "Forest", "Bosque", Rgba(50, 160, 80), Rgba(140, 90, 50), false },
    { "royal", "Royal", "Real", Rgba(130, 80, 230), Rgba(250, 200, 60), false },
    { "synthwave", "Synthwave", "Synthwave", Rgba(255, 70, 190), Rgba(120, 60, 230), true },
    { "candy", "Candy", "Caramelo", Rgba(255, 120, 190), Rgba(110, 205, 255), false },
    { "coffee", "Coffee", "Caf\xC3\xA9", Rgba(130, 84, 52), Rgba(240, 225, 195), false },
    { "lime-charcoal", "Lime & Charcoal", "Lima y carb\xC3\xB3n", Rgba(170, 235, 40), Rgba(58, 62, 70), false },
    { "cherry-cream", "Cherry & Cream", "Cereza y crema", Rgba(210, 30, 70), Rgba(255, 240, 215), false },
    { "steel", "Steel", "Acero", Rgba(135, 145, 160), Rgba(70, 120, 190), false },
    { "toxic", "Toxic", "T\xC3\xB3xico", Rgba(160, 255, 30), Rgba(150, 50, 210), false },
    { "peach", "Peach", "Melocot\xC3\xB3n", Rgba(255, 190, 150), Rgba(255, 110, 100), true },
    { "midnight", "Midnight", "Medianoche", Rgba(30, 50, 130), Rgba(200, 210, 230), false },
    { "rose-gold", "Rose Gold", "Oro rosa", Rgba(230, 150, 140), Rgba(245, 210, 170), true },
    { "emerald-gold", "Emerald & Gold", "Esmeralda y oro", Rgba(20, 170, 110), Rgba(235, 190, 60), false },
    { "cyber", "Cyber Yellow & Teal", "Amarillo cyber y turquesa", Rgba(255, 230, 0), Rgba(0, 190, 180), false },
    { "mono", "Monochrome", "Monocromo", Rgba(245, 245, 245), Rgba(110, 112, 118), true },
};
const int kColorPresetCount = (int)(sizeof(kColorPresets) / sizeof(kColorPresets[0]));

} // namespace refix::overlay::ui
