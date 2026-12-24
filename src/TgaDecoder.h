// Bildanzeige -- Copyright (C) 2026 EvilKnievel89
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Freie Software unter der GNU GPL, Version 3 oder einer späteren: weitergeben
// und verändern ist erlaubt, solange Quelltext und Lizenz mitgehen. Ohne jede
// Gewährleistung. Wortlaut in LICENSE, Erklärung in LIZENZ.md.

#pragma once

#include "Common.h"

#include <wincodec.h>

#include <string>

// Die Endung des einen Formats, das die Anwendung selbst dekodiert.
constexpr wchar_t kTgaExtension[] = L".tga";

// Öffnet eine Bilddatei -- der eine Weg dafür, im UI-Thread wie im
// Hintergrund-Thread.
//
// Für Targa liefert Windows keinen Decoder, auch nicht über den Store. Der
// eigene gibt sich als gewöhnlicher IWICBitmapDecoder aus; Umwandeln,
// Verkleinern und Drucken merken von dem Unterschied nichts. Alles andere geht
// unverändert an WIC.
HRESULT OpenDecoder(IWICImagingFactory* factory, const std::wstring& path,
                    IWICBitmapDecoder** decoder);
