// Bildanzeige -- Copyright (C) 2026 EvilKnievel89
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Freie Software unter der GNU GPL, Version 3 oder einer späteren: weitergeben
// und verändern ist erlaubt, solange Quelltext und Lizenz mitgehen. Ohne jede
// Gewährleistung. Wortlaut in LICENSE, Erklärung in LIZENZ.md.

// Liest der eigene Targa-Decoder richtig?
//
//     tga.exe
//
// Für Targa liefert Windows keinen Decoder, also auch nichts, wogegen sich
// vergleichen ließe. Jedes Prüfstück entsteht deshalb hier aus demselben Bild
// von 3 x 2 Punkten, dessen Farben feststehen: sechs verschiedene, damit eine
// vertauschte Zeile, Spalte oder Farbe auffällt. Gelesen wird mit OpenDecoder
// aus der Anwendung, nicht mit einer nachgebauten Fassung.
//
// Die Prüfstücke liegen im laufenden Verzeichnis und werden wieder gelöscht.

#include "TgaDecoder.h"

#include <cstdint>
#include <cstdio>
#include <vector>

#include <fcntl.h>
#include <io.h>

namespace
{
    using Bytes = std::vector<BYTE>;

    constexpr UINT kWidth = 3;
    constexpr UINT kHeight = 2;

    // 0xAARRGGBB, oberste Zeile zuerst. Nur 0 und 255, damit auch 16 Bit
    // verlustfrei bleiben.
    const std::vector<uint32_t> kColors = {
        0xFFFF0000, 0xFF00FF00, 0xFF0000FF,
        0xFFFFFF00, 0xFFFF00FF, 0xFF000000,
    };

    ComPtr<IWICImagingFactory> g_factory;
    int g_failed = 0;

    bool Write(const wchar_t* path, const Bytes& data)
    {
        FILE* file = nullptr;
        if (_wfopen_s(&file, path, L"wb") != 0) return false;
        const bool ok = fwrite(data.data(), 1, data.size(), file) == data.size();
        fclose(file);
        return ok;
    }

    // Derselbe Ablauf wie im Hintergrund-Thread, bis zu den fertigen Pixeln.
    HRESULT Read(const wchar_t* path, std::vector<uint32_t>& pixels)
    {
        ComPtr<IWICBitmapDecoder> decoder;
        HRESULT hr = OpenDecoder(g_factory.Get(), path, &decoder);
        if (FAILED(hr)) return hr;

        ComPtr<IWICBitmapFrameDecode> frame;
        hr = decoder->GetFrame(0, &frame);
        if (FAILED(hr)) return hr;

        UINT width = 0, height = 0;
        hr = frame->GetSize(&width, &height);
        if (FAILED(hr)) return hr;

        ComPtr<IWICFormatConverter> converter;
        hr = g_factory->CreateFormatConverter(&converter);
        if (SUCCEEDED(hr))
            hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                       WICBitmapDitherTypeNone, nullptr, 0.0,
                                       WICBitmapPaletteTypeCustom);
        if (FAILED(hr)) return hr;

        // Der Hintergrund-Thread fängt jenseits der Grenze gar nicht erst an.
        // Gefragt ist hier, ob auch der Decoder selbst sie einhält: ein
        // einziger verlangter Punkt darf nicht das ganze Bild bestellen.
        if (static_cast<unsigned long long>(width) * height > kMaxImagePixels)
        {
            const WICRect corner = { 0, 0, 1, 1 };
            uint32_t pixel = 0;
            return frame->CopyPixels(&corner, 4, 4, reinterpret_cast<BYTE*>(&pixel));
        }

        ComPtr<IWICBitmap> bitmap;
        hr = g_factory->CreateBitmapFromSource(converter.Get(), WICBitmapCacheOnLoad, &bitmap);
        if (FAILED(hr)) return hr;

        pixels.assign(static_cast<size_t>(width) * height, 0);
        return bitmap->CopyPixels(nullptr, width * 4, static_cast<UINT>(pixels.size() * 4),
                                  reinterpret_cast<BYTE*>(pixels.data()));
    }

    void Report(const wchar_t* label, bool ok, const wchar_t* found)
    {
        wprintf(L"  %-46s %s%s\n", label, ok ? L"ok" : L"FALSCH: ", ok ? L"" : found);
        if (!ok) ++g_failed;
    }

    void Expect(const wchar_t* label, const Bytes& data, const std::vector<uint32_t>& wanted,
                const wchar_t* path = L"probe.tga")
    {
        std::vector<uint32_t> pixels;
        const HRESULT hr = Write(path, data) ? Read(path, pixels) : E_FAIL;
        DeleteFileW(path);

        std::wstring found;
        wchar_t text[16];
        if (FAILED(hr))
        {
            swprintf(text, 16, L"0x%08lX", hr);
            found = text;
        }
        for (uint32_t pixel : pixels)
        {
            swprintf(text, 16, L"%08X ", pixel);
            found += text;
        }
        Report(label, SUCCEEDED(hr) && pixels == wanted, found.c_str());
    }

    void ExpectFailure(const wchar_t* label, const Bytes& data)
    {
        std::vector<uint32_t> pixels;
        const HRESULT hr = Write(L"probe.tga", data) ? Read(L"probe.tga", pixels) : S_OK;
        DeleteFileW(L"probe.tga");
        Report(label, FAILED(hr), L"angenommen");
    }

    Bytes Header(BYTE type, BYTE depth, BYTE descriptor, UINT width = kWidth,
                 UINT height = kHeight)
    {
        Bytes data(18, 0);
        data[2] = type;
        data[12] = static_cast<BYTE>(width);
        data[13] = static_cast<BYTE>(width >> 8);
        data[14] = static_cast<BYTE>(height);
        data[15] = static_cast<BYTE>(height >> 8);
        data[16] = depth;
        data[17] = descriptor;
        return data;
    }

    void Append(Bytes& data, uint32_t color, UINT bits)
    {
        const BYTE a = static_cast<BYTE>(color >> 24), r = static_cast<BYTE>(color >> 16);
        const BYTE g = static_cast<BYTE>(color >> 8), b = static_cast<BYTE>(color);
        if (bits == 16)
        {
            const UINT value = (a >= 128 ? 0x8000u : 0u) | ((r >> 3) << 10) | ((g >> 3) << 5) |
                               (b >> 3);
            data.push_back(static_cast<BYTE>(value));
            data.push_back(static_cast<BYTE>(value >> 8));
            return;
        }
        data.insert(data.end(), { b, g, r });
        if (bits == 32) data.push_back(a);
    }

    // Die Farben in der Reihenfolge, die der Deskriptor ansagt.
    std::vector<uint32_t> Ordered(const std::vector<uint32_t>& colors, BYTE descriptor)
    {
        std::vector<uint32_t> result;
        for (UINT y = 0; y < kHeight; ++y)
            for (UINT x = 0; x < kWidth; ++x)
            {
                const UINT row = (descriptor & 0x20) != 0 ? y : kHeight - 1 - y;
                const UINT column = (descriptor & 0x10) != 0 ? kWidth - 1 - x : x;
                result.push_back(colors[row * kWidth + column]);
            }
        return result;
    }

    Bytes TrueColor(BYTE bits, BYTE descriptor, const std::vector<uint32_t>& colors = kColors)
    {
        Bytes data = Header(2, bits, descriptor);
        for (uint32_t color : Ordered(colors, descriptor))
            Append(data, color, bits);
        return data;
    }

    // Erweiterung und Fußzeile nach Targa 2.0; attributes sagt, was der vierte
    // Kanal bedeutet.
    Bytes WithExtension(Bytes data, BYTE attributes)
    {
        const size_t offset = data.size();
        Bytes extension(495, 0);
        extension[0] = 0xEF;
        extension[1] = 0x01;
        extension[494] = attributes;
        data.insert(data.end(), extension.begin(), extension.end());

        for (int shift = 0; shift < 32; shift += 8)
            data.push_back(static_cast<BYTE>(offset >> shift));
        data.insert(data.end(), 4, 0);
        const char signature[] = "TRUEVISION-XFILE.";
        data.insert(data.end(), signature, signature + sizeof(signature));
        return data;
    }

    std::vector<uint32_t> WithAlpha(std::vector<uint32_t> colors, uint32_t alpha)
    {
        for (uint32_t& color : colors)
            color = (color & 0x00FFFFFF) | (alpha << 24);
        return colors;
    }

    // Vormultipliziert, wie Direct2D es bekommt. Bei Kanälen, die nur 0 oder
    // 255 sind, ist das Ergebnis 0 oder der Alphawert, ohne Rundung.
    std::vector<uint32_t> Premultiplied(const std::vector<uint32_t>& colors)
    {
        std::vector<uint32_t> result;
        for (uint32_t color : colors)
        {
            const uint32_t alpha = color >> 24;
            uint32_t value = alpha << 24;
            for (int shift = 0; shift < 24; shift += 8)
                value |= (((color >> shift) & 0xFF) != 0 ? alpha : 0) << shift;
            result.push_back(value);
        }
        return result;
    }
}

int wmain()
{
    _setmode(_fileno(stdout), _O_U8TEXT);

    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&g_factory))))
        return 1;

    // Warum der eigene Decoder zuerst gefragt wird und nicht WIC.
    wprintf(L"Dasselbe 24-Bit-Targa unmittelbar an WIC gegeben:\n");
    {
        Write(L"probe.tga", TrueColor(24, 0));
        ComPtr<IWICBitmapDecoder> decoder;
        const HRESULT hr = g_factory->CreateDecoderFromFilename(
            L"probe.tga", nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
        // Ein unbekanntes Format wäre COMPONENTNOTFOUND. BADIMAGE heißt: ein
        // Decoder hat die Datei für seine gehalten und ist daran gescheitert.
        wprintf(L"  0x%08lX%s\n\n", hr,
                hr == WINCODEC_ERR_COMPONENTNOTFOUND ? L" -- Format unbekannt"
                : hr == WINCODEC_ERR_BADIMAGE        ? L" -- für etwas anderes gehalten"
                                                     : L"");
        decoder.Reset();
        DeleteFileW(L"probe.tga");
    }

    wprintf(L"Farbtiefen und Reihenfolge:\n");
    Expect(L"24 Bit, unterste Zeile zuerst", TrueColor(24, 0x00), kColors);
    Expect(L"24 Bit, oberste Zeile zuerst", TrueColor(24, 0x20), kColors);
    Expect(L"24 Bit, von rechts nach links", TrueColor(24, 0x10), kColors);
    Expect(L"24 Bit, von rechts oben", TrueColor(24, 0x30), kColors);
    Expect(L"16 Bit", TrueColor(16, 0x00), kColors);
    Expect(L"Endung in Großbuchstaben", TrueColor(24, 0x00), kColors, L"PROBE.TGA");
    {
        Bytes data = Header(3, 8, 0x20);
        const Bytes levels = { 0, 51, 102, 153, 204, 255 };
        data.insert(data.end(), levels.begin(), levels.end());
        std::vector<uint32_t> wanted;
        for (BYTE level : levels) wanted.push_back(0xFF000000 | level * 0x010101u);
        Expect(L"8 Bit Graustufen", data, wanted);

        data = Header(3, 16, 0x28);
        for (BYTE level : levels) data.insert(data.end(), { level, 255 });
        Expect(L"8 Bit Graustufen mit Alpha", data, wanted);
    }
    {
        // Die Tabelle beginnt bei Nummer 5, davor steht ein Kommentar.
        Bytes data = Header(1, 8, 0x20);
        data[0] = 4;
        data[1] = 1;
        data[3] = 5;
        data[5] = 6;
        data[7] = 24;
        data.insert(data.end(), { 'T', 'e', 's', 't' });
        for (uint32_t color : kColors) Append(data, color, 24);
        Bytes outside = data;
        data.insert(data.end(), { 5, 6, 7, 8, 9, 10 });
        Expect(L"Farbtabelle, Nummern ab 5", data, kColors);

        outside.insert(outside.end(), { 5, 6, 7, 8, 9, 200 });
        Expect(L"Nummer außerhalb der Tabelle wird schwarz", outside, kColors);

        data = Header(2, 24, 0x20);
        data[1] = 1;
        data[5] = 2;
        data[7] = 16;
        data.insert(data.end(), { 1, 2, 3, 4 });
        for (uint32_t color : kColors) Append(data, color, 24);
        Expect(L"Echtfarben mit überzähliger Farbtabelle", data, kColors);
    }

    wprintf(L"\nRLE:\n");
    {
        // Ein Lauf aus vier Punkten geht über das Zeilenende hinaus.
        const std::vector<uint32_t> colors = { kColors[0], kColors[1], kColors[1],
                                               kColors[1], kColors[1], kColors[2] };
        Bytes data = Header(10, 24, 0x20);
        data.push_back(0x00);
        Append(data, colors[0], 24);
        data.push_back(0x83);
        Append(data, colors[1], 24);
        Bytes cut = data;
        data.push_back(0x00);
        Append(data, colors[5], 24);
        Expect(L"Lauf über das Zeilenende", data, colors);

        std::vector<uint32_t> partial = colors;
        partial[5] = 0;
        Expect(L"abgeschnitten: was da ist, wird gezeigt", cut, partial);

        cut.push_back(0xFF);
        Append(cut, colors[1], 24);
        std::vector<uint32_t> over = colors;
        over[5] = colors[1];
        Expect(L"Lauf über das Bildende hinaus", cut, over);
    }

    wprintf(L"\nDer vierte Kanal:\n");
    const std::vector<uint32_t> half = WithAlpha(kColors, 0x80);
    Expect(L"acht Alphabits: gilt", TrueColor(32, 0x08, half), Premultiplied(half));
    Expect(L"keine Alphabits: Füllsel", TrueColor(32, 0x00, half), kColors);
    Expect(L"überall Null: undurchsichtig", TrueColor(32, 0x08, WithAlpha(kColors, 0)), kColors);
    Expect(L"Erweiterung sagt 2: gilt nicht",
           WithExtension(TrueColor(32, 0x08, half), 2), kColors);
    Expect(L"Erweiterung sagt 3: gilt",
           WithExtension(TrueColor(32, 0x08, half), 3), Premultiplied(half));
    Expect(L"Erweiterung sagt 4: schon vormultipliziert",
           WithExtension(TrueColor(32, 0x08, Premultiplied(half)), 4), Premultiplied(half));

    wprintf(L"\nWas kein brauchbares Targa ist:\n");
    ExpectFailure(L"leere Datei", {});
    ExpectFailure(L"nur der Kopf", Header(2, 24, 0));
    ExpectFailure(L"Breite Null", Header(2, 24, 0, 0, 2));
    ExpectFailure(L"unbekannte Bildart", Header(32, 24, 0));
    ExpectFailure(L"65535 x 65535 in 21 Byte", [] {
        Bytes data = Header(2, 24, 0, 65535, 65535);
        data.insert(data.end(), { 1, 2, 3 });
        return data;
    }());
    {
        // Ein 1x1-BMP, das nur .tga heißt: WIC liest es nach seinem Inhalt.
        Bytes bmp = { 'B', 'M', 58, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0,
                      1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 24, 0 };
        bmp.resize(54, 0);
        bmp.insert(bmp.end(), { 0, 0, 255, 0 });
        Expect(L"falsch benanntes BMP wird trotzdem gezeigt", bmp, { 0xFFFF0000 });
    }

    wprintf(L"\n%s\n", g_failed == 0 ? L"Alles richtig." : L"Es gibt Abweichungen.");
    g_factory.Reset();
    CoUninitialize();
    return g_failed == 0 ? 0 : 1;
}
