#ifndef LUI_COLORS_H
#define LUI_COLORS_H

#include "../core/renderer.h"

namespace LUI {
namespace Colors {

// Base colors
const Color Transparent(0, 0, 0, 0);
const Color Black(0, 0, 0);
const Color White(255, 255, 255);

// Gray scale
const Color Gray50(250, 250, 250);
const Color Gray100(245, 245, 245);
const Color Gray200(229, 229, 229);
const Color Gray300(212, 212, 212);
const Color Gray400(163, 163, 163);
const Color Gray500(115, 115, 115);
const Color Gray600(82, 82, 82);
const Color Gray700(64, 64, 64);
const Color Gray800(38, 38, 38);
const Color Gray900(23, 23, 23);

// Primary colors - Apple-inspired
const Color Blue(0, 122, 255);
const Color Green(52, 199, 89);
const Color Indigo(88, 86, 214);
const Color Orange(255, 149, 0);
const Color Pink(255, 45, 85);
const Color Purple(175, 82, 222);
const Color Red(255, 59, 48);
const Color Teal(90, 200, 250);
const Color Yellow(255, 204, 0);

// System colors
const Color SystemBackground(28, 28, 30);
const Color SystemBackgroundLight(242, 242, 247);
const Color SecondaryBackground(44, 44, 46);
const Color SecondaryBackgroundLight(255, 255, 255);
const Color TertiaryBackground(58, 58, 60);
const Color TertiaryBackgroundLight(242, 242, 247);

// Text colors
const Color TextPrimary(255, 255, 255);
const Color TextPrimaryLight(0, 0, 0);
const Color TextSecondary(174, 174, 178);
const Color TextSecondaryLight(142, 142, 147);
const Color TextTertiary(99, 99, 102);

// UI Element colors
const Color Separator(58, 58, 60);
const Color SeparatorLight(198, 198, 200);
const Color Fill(120, 120, 128, 0.36 * 255);
const Color FillSecondary(120, 120, 128, 0.32 * 255);
const Color FillTertiary(120, 120, 128, 0.24 * 255);

// Window control buttons
const Color CloseButton(255, 95, 87);
const Color MinimizeButton(255, 189, 46);
const Color MaximizeButton(40, 201, 64);

// Accent colors for themes
const Color AccentBlue(0, 122, 255);
const Color AccentPurple(175, 82, 222);
const Color AccentPink(255, 45, 85);
const Color AccentRed(255, 59, 48);
const Color AccentOrange(255, 149, 0);
const Color AccentYellow(255, 204, 0);
const Color AccentGreen(52, 199, 89);
const Color AccentTeal(90, 200, 250);

} // namespace Colors
} // namespace LUI

#endif // LUI_COLORS_H
