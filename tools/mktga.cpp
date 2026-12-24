// Bildanzeige -- Copyright (C) 2026 EvilKnievel89
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Freie Software unter der GNU GPL, Version 3 oder einer späteren: weitergeben
// und verändern ist erlaubt, solange Quelltext und Lizenz mitgehen. Ohne jede
// Gewährleistung. Wortlaut in LICENSE, Erklärung in LIZENZ.md.

// Testdaten für den eigenen Targa-Decoder. Schreibt in das laufende
// Verzeichnis:
//
//   farben.tga   240 x 160, 24 Bit, unkomprimiert, unterste Zeile zuerst --
//                die gewöhnlichste Spielart. Weißer Block oben links, Balken
//                in Rot, Grün, Blau von links nach rechts: steht das Bild auf
//                dem Kopf oder sind Rot und Blau vertauscht, sieht man es.
//   alpha.tga    240 x 160, 32 Bit, RLE. Derselbe Aufbau, aber die Balken
//                werden nach unten hin durchsichtig.
//
// WIC kann Targa weder lesen noch schreiben; die Bytes entstehen deshalb hier
// von Hand. Die Einzelfälle des Formats prüft tools\pruefungen\tga.cpp.

#include <cstdint>
#include <cstdio>
#include <vector>

namespace
{
    constexpr int kWidth = 240;
    constexpr int kHeight = 160;

    using Bytes = std::vector<uint8_t>;

    // 0xAARRGGBB
    uint32_t ColorAt(int x, int y, bool fade)
    {
        if (x < 40 && y < 40) return 0xFFFFFFFF;
        const uint32_t alpha = fade ? static_cast<uint32_t>(255 - y * 255 / (kHeight - 1)) : 255u;
        const uint32_t bars[] = { 0xFF0000, 0x00FF00, 0x0000FF };
        return (alpha << 24) | bars[x / (kWidth / 3)];
    }

    void Append(Bytes& data, uint32_t color, int bytes)
    {
        for (int i = 0; i < bytes; ++i)
            data.push_back(static_cast<uint8_t>(color >> (8 * i)));
    }

    Bytes Header(uint8_t type, uint8_t depth, uint8_t descriptor)
    {
        Bytes data(18, 0);
        data[2] = type;
        data[12] = kWidth;
        data[14] = kHeight;
        data[16] = depth;
        data[17] = descriptor;
        return data;
    }

    bool Write(const char* path, const Bytes& data)
    {
        FILE* file = nullptr;
        if (fopen_s(&file, path, "wb") != 0) return false;
        const bool ok = fwrite(data.data(), 1, data.size(), file) == data.size();
        fclose(file);
        printf("%s: %zu Byte\n", path, data.size());
        return ok;
    }
}

int main()
{
    Bytes plain = Header(2, 24, 0x00);
    for (int y = kHeight - 1; y >= 0; --y)
        for (int x = 0; x < kWidth; ++x)
            Append(plain, ColorAt(x, y, false), 3);

    // Oberste Zeile zuerst, acht Alphabits. Jede Zeile besteht aus Läufen.
    Bytes packed = Header(10, 32, 0x28);
    for (int y = 0; y < kHeight; ++y)
    {
        for (int x = 0; x < kWidth;)
        {
            const uint32_t color = ColorAt(x, y, true);
            int run = 1;
            while (run < 128 && x + run < kWidth && ColorAt(x + run, y, true) == color)
                ++run;
            packed.push_back(static_cast<uint8_t>(0x80 | (run - 1)));
            Append(packed, color, 4);
            x += run;
        }
    }

    return Write("farben.tga", plain) && Write("alpha.tga", packed) ? 0 : 1;
}
