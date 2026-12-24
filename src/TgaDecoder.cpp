// Bildanzeige -- Copyright (C) 2026 EvilKnievel89
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Freie Software unter der GNU GPL, Version 3 oder einer späteren: weitergeben
// und verändern ist erlaubt, solange Quelltext und Lizenz mitgehen. Ohne jede
// Gewährleistung. Wortlaut in LICENSE, Erklärung in LIZENZ.md.

#include "TgaDecoder.h"

#include <shlwapi.h>
#include <wrl/implements.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

namespace
{
    using Microsoft::WRL::ChainInterfaces;
    using Microsoft::WRL::ClassicCom;
    using Microsoft::WRL::RuntimeClass;
    using Microsoft::WRL::RuntimeClassFlags;

    // {5F0B0B3E-7C0E-4B57-9C53-2C1E6D9A7A41} -- eine eigene Kennung, denn WIC
    // führt für Targa keine. Gefragt wird nur, ob es ein GIF ist.
    constexpr GUID kContainerFormatTga = {
        0x5f0b0b3e, 0x7c0e, 0x4b57, { 0x9c, 0x53, 0x2c, 0x1e, 0x6d, 0x9a, 0x7a, 0x41 }
    };

    constexpr size_t kHeaderSize = 18;
    constexpr size_t kFooterSize = 26;
    constexpr DWORD kExtensionSize = 495;
    constexpr UINT kBytesPerPixel = 4;

    enum class AlphaMode
    {
        Opaque,          // kein Alphakanal, oder einer ohne Bedeutung
        Straight,
        Premultiplied,
    };

    struct TgaInfo
    {
        UINT width = 0;
        UINT height = 0;
        bool mapped = false;         // Bildpunkte sind Nummern in der Farbtabelle
        bool gray = false;
        bool rle = false;
        bool topDown = false;
        bool rightToLeft = false;
        UINT pixelBytes = 0;         // je Bildpunkt in der Datei
        UINT mapFirst = 0;           // Nummer des ersten Eintrags
        UINT mapLength = 0;
        UINT mapEntryBytes = 0;
        ULONGLONG mapOffset = 0;
        ULONGLONG pixelOffset = 0;
        AlphaMode alpha = AlphaMode::Opaque;
    };

    // Liest gepuffert. Ein Lauf im RLE-Strom ist wenige Byte lang; jeden
    // einzeln von Windows zu holen wäre um Größenordnungen zu langsam, und die
    // Datei ganz in den Speicher zu ziehen kostete ihn doppelt.
    class FileReader
    {
    public:
        FileReader() = default;
        FileReader(const FileReader&) = delete;
        FileReader& operator=(const FileReader&) = delete;

        ~FileReader()
        {
            if (file_ != INVALID_HANDLE_VALUE)
                CloseHandle(file_);
        }

        HRESULT Open(const std::wstring& path)
        {
            file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file_ == INVALID_HANDLE_VALUE)
                return HRESULT_FROM_WIN32(GetLastError());

            LARGE_INTEGER size{};
            if (!GetFileSizeEx(file_, &size))
                return HRESULT_FROM_WIN32(GetLastError());

            size_ = static_cast<ULONGLONG>(size.QuadPart);
            buffer_.resize(64 * 1024);
            return S_OK;
        }

        ULONGLONG Size() const { return size_; }

        bool Seek(ULONGLONG offset)
        {
            position_ = filled_ = 0;
            LARGE_INTEGER target{};
            target.QuadPart = static_cast<LONGLONG>(offset);
            return Check(SetFilePointerEx(file_, target, nullptr, FILE_BEGIN));
        }

        // false am Dateiende ebenso wie bei einem Lesefehler; welches von
        // beiden es war, sagt Error().
        bool Read(BYTE* target, size_t count)
        {
            while (count > 0)
            {
                if (position_ == filled_ && !Fill())
                    return false;

                const size_t part = std::min(count, filled_ - position_);
                std::memcpy(target, buffer_.data() + position_, part);
                position_ += part;
                target += part;
                count -= part;
            }
            return true;
        }

        HRESULT Error() const { return error_; }

    private:
        bool Check(BOOL ok)
        {
            if (!ok)
                error_ = HRESULT_FROM_WIN32(GetLastError());
            return ok != FALSE;
        }

        bool Fill()
        {
            DWORD read = 0;
            position_ = filled_ = 0;
            if (!Check(ReadFile(file_, buffer_.data(), static_cast<DWORD>(buffer_.size()), &read,
                                nullptr)))
            {
                return false;
            }
            filled_ = read;
            return read > 0;
        }

        HANDLE file_ = INVALID_HANDLE_VALUE;
        ULONGLONG size_ = 0;
        std::vector<BYTE> buffer_;
        size_t position_ = 0;
        size_t filled_ = 0;
        HRESULT error_ = S_OK;
    };

    UINT Word(const BYTE* data)
    {
        return static_cast<UINT>(data[0]) | (static_cast<UINT>(data[1]) << 8);
    }

    DWORD DoubleWord(const BYTE* data)
    {
        return Word(data) | (static_cast<DWORD>(Word(data + 2)) << 16);
    }

    bool IsColorDepth(UINT bits)
    {
        return bits == 15 || bits == 16 || bits == 24 || bits == 32;
    }

    // Targa 2.0 hängt hinten eine Erweiterung an, und darin steht, was der
    // vierte Kanal bedeutet: 1 und 2 heißen "steht etwas, gilt aber nicht",
    // 3 ist gewöhnliches Alpha, 4 vormultipliziertes. Liefert 0, wo nichts
    // darüber zu erfahren ist -- dann entscheidet der Dateikopf.
    BYTE ReadAttributesType(FileReader& reader)
    {
        constexpr char kSignature[] = "TRUEVISION-XFILE.";   // samt Nullbyte

        BYTE footer[kFooterSize]{};
        if (reader.Size() < kHeaderSize + kFooterSize ||
            !reader.Seek(reader.Size() - kFooterSize) || !reader.Read(footer, sizeof(footer)) ||
            std::memcmp(footer + 8, kSignature, sizeof(kSignature)) != 0)
        {
            return 0;
        }

        const ULONGLONG offset = DoubleWord(footer);
        BYTE extension[kExtensionSize]{};
        if (offset < kHeaderSize || offset + kExtensionSize > reader.Size() ||
            !reader.Seek(offset) || !reader.Read(extension, sizeof(extension)) ||
            Word(extension) < kExtensionSize)
        {
            return 0;
        }
        return extension[kExtensionSize - 1];
    }

    // Targa hat keine Signatur am Anfang. Ob es eines ist, sagt nur, ob die
    // Felder des Kopfes zueinander passen; geprüft wird deshalb jedes, das
    // nicht beliebig sein darf. PNG, JPEG, GIF, BMP, TIFF und WebP fallen
    // schon am zweiten Byte durch.
    HRESULT ReadInfo(FileReader& reader, TgaInfo& info)
    {
        BYTE header[kHeaderSize]{};
        if (!reader.Seek(0) || !reader.Read(header, sizeof(header)))
            return FAILED(reader.Error()) ? reader.Error() : WINCODEC_ERR_UNKNOWNIMAGEFORMAT;

        const BYTE mapType = header[1];
        const BYTE imageType = header[2];
        const UINT mapEntryBits = header[7];
        const UINT depth = header[16];
        const BYTE descriptor = header[17];

        if (mapType > 1)
            return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;

        info.rle = (imageType & 8) != 0;
        bool depthOk = false;
        switch (imageType)
        {
        case 1: case 9:
            info.mapped = true;
            depthOk = depth == 8 || depth == 15 || depth == 16;
            break;
        case 2: case 10:
            depthOk = IsColorDepth(depth);
            break;
        case 3: case 11:
            info.gray = true;
            depthOk = depth == 8 || depth == 16;
            break;
        default:
            break;
        }

        info.width = Word(header + 12);
        info.height = Word(header + 14);
        if (!depthOk || info.width == 0 || info.height == 0)
            return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;

        // Eine Farbtabelle darf auch bei Echtfarben dastehen; dort ist sie nur
        // zu überspringen.
        if (mapType == 1)
        {
            info.mapFirst = Word(header + 3);
            info.mapLength = Word(header + 5);
            info.mapEntryBytes = (mapEntryBits + 7) / 8;
        }
        if (info.mapped && (info.mapLength == 0 || !IsColorDepth(mapEntryBits)))
            return WINCODEC_ERR_UNKNOWNIMAGEFORMAT;

        info.pixelBytes = (depth + 7) / 8;
        info.rightToLeft = (descriptor & 0x10) != 0;
        info.topDown = (descriptor & 0x20) != 0;
        info.mapOffset = kHeaderSize + header[0];
        info.pixelOffset =
            info.mapOffset + static_cast<ULONGLONG>(info.mapLength) * info.mapEntryBytes;

        // Ob der vierte Kanal zählt, steht im Kopf. Vier Byte je Bildpunkt
        // allein genügen nicht: ohne Alphabits ist das vierte Füllsel, und wer
        // es trotzdem als Alpha nimmt, zeigt ein leeres Fenster.
        const UINT colorBits = info.mapped ? mapEntryBits : depth;
        const bool room = colorBits == 32 || colorBits == 16;
        const BYTE attributes = ReadAttributesType(reader);
        if (room && attributes == 4)
            info.alpha = AlphaMode::Premultiplied;
        else if (room && (attributes == 3 || (attributes == 0 && (descriptor & 0x0F) != 0)))
            info.alpha = AlphaMode::Straight;

        return reader.Error();
    }

    // Ein Farbwert aus der Datei als 0xAARRGGBB, im Speicher also B, G, R, A.
    uint32_t ToColor(const BYTE* raw, UINT bytes, bool gray)
    {
        if (gray)
        {
            const uint32_t alpha = bytes == 2 ? raw[1] : 0xFFu;
            return (alpha << 24) | (raw[0] * 0x010101u);
        }

        if (bytes == 2)
        {
            const uint32_t value = Word(raw);
            const auto wide = [](uint32_t five) { return (five << 3) | (five >> 2); };
            const uint32_t alpha = (value & 0x8000) != 0 ? 0xFFu : 0u;
            return (alpha << 24) | (wide((value >> 10) & 31) << 16) |
                   (wide((value >> 5) & 31) << 8) | wide(value & 31);
        }

        const uint32_t alpha = bytes == 4 ? raw[3] : 0xFFu;
        return (alpha << 24) | (static_cast<uint32_t>(raw[2]) << 16) |
               (static_cast<uint32_t>(raw[1]) << 8) | raw[0];
    }

    HRESULT DecodePixels(const std::wstring& path, const TgaInfo& info,
                         std::vector<uint32_t>& pixels)
    {
        const size_t total = static_cast<size_t>(info.width) * info.height;
        if (total > kMaxImagePixels)
            return WINCODEC_ERR_IMAGESIZEOUTOFRANGE;

        FileReader reader;
        HRESULT hr = reader.Open(path);
        if (FAILED(hr))
            return hr;

        const uint32_t opaque = info.alpha == AlphaMode::Opaque ? 0xFF000000u : 0u;

        std::vector<uint32_t> map;
        if (info.mapped)
        {
            map.resize(info.mapLength);
            if (!reader.Seek(info.mapOffset))
                return reader.Error();
            for (uint32_t& entry : map)
            {
                BYTE raw[4]{};
                if (!reader.Read(raw, info.mapEntryBytes))
                    return FAILED(reader.Error()) ? reader.Error() : WINCODEC_ERR_BADIMAGE;
                entry = ToColor(raw, info.mapEntryBytes, false) | opaque;
            }
        }

        if (!reader.Seek(info.pixelOffset))
            return reader.Error();

        pixels.assign(total, 0);

        const auto readColor = [&](uint32_t& color)
        {
            BYTE raw[4]{};
            if (!reader.Read(raw, info.pixelBytes))
                return false;

            if (!info.mapped)
            {
                color = ToColor(raw, info.pixelBytes, info.gray) | opaque;
                return true;
            }

            // Eine Nummer außerhalb der Tabelle ist ein Fehler der Datei, aber
            // kein Grund, den Rest nicht zu zeigen.
            const UINT index = info.pixelBytes == 2 ? Word(raw) : raw[0];
            const bool known = index >= info.mapFirst && index - info.mapFirst < map.size();
            color = known ? map[index - info.mapFirst] : 0xFF000000u;
            return true;
        };

        // Gezählt wird in der Reihenfolge der Datei; wohin der Punkt gehört,
        // ergibt sich erst beim Ablegen. Üblich ist die unterste Zeile zuerst.
        uint32_t seenAlpha = 0;
        UINT x = 0;
        UINT y = 0;
        const auto put = [&](uint32_t color)
        {
            const size_t row = info.topDown ? y : info.height - 1 - y;
            const size_t column = info.rightToLeft ? info.width - 1 - x : x;
            pixels[row * info.width + column] = color;
            seenAlpha |= color & 0xFF000000u;
            if (++x == info.width)
            {
                x = 0;
                ++y;
            }
        };

        // Bricht die Datei mittendrin ab, bleibt stehen, was bis dahin kam --
        // so hält es WIC bei PNG und JPEG auch.
        size_t done = 0;
        bool more = true;
        while (more && done < total)
        {
            // Ohne RLE ist das ganze Bild ein einziges Paket. Mit RLE darf
            // eines über das Zeilenende hinausreichen: die Fassung 2.0
            // verbietet es, ältere Programme schrieben es trotzdem.
            size_t count = total - done;
            bool run = false;
            if (info.rle)
            {
                BYTE packet = 0;
                if (!reader.Read(&packet, 1))
                    break;
                run = (packet & 0x80) != 0;
                count = std::min<size_t>(count, (packet & 0x7Fu) + 1u);
            }

            uint32_t color = 0;
            for (size_t i = 0; i < count; ++i)
            {
                if (!run || i == 0)
                {
                    more = readColor(color);
                    if (!more)
                        break;
                }
                put(color);
                ++done;
            }
        }

        if (FAILED(reader.Error()))
            return reader.Error();
        if (done == 0)
            return WINCODEC_ERR_BADIMAGE;

        // Manche Programme melden acht Alphabits an und füllen sie mit Null.
        // Ein vollständig durchsichtiges Bild will niemand gespeichert haben.
        if (seenAlpha == 0)
        {
            for (uint32_t& pixel : pixels)
                pixel |= 0xFF000000u;
        }
        return S_OK;
    }

    // Das eine Bild der Datei. Dekodiert wird erst, wenn jemand Pixel verlangt:
    // im UI-Thread werden nur Maße und Metadaten erfragt.
    class TgaFrame : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
                                         ChainInterfaces<IWICBitmapFrameDecode, IWICBitmapSource>>
    {
    public:
        TgaFrame(const std::wstring& path, const TgaInfo& info) : path_(path), info_(info) {}

        IFACEMETHODIMP GetSize(UINT* width, UINT* height) override
        {
            if (width == nullptr || height == nullptr)
                return E_INVALIDARG;
            *width = info_.width;
            *height = info_.height;
            return S_OK;
        }

        IFACEMETHODIMP GetPixelFormat(WICPixelFormatGUID* format) override
        {
            if (format == nullptr)
                return E_INVALIDARG;
            *format = info_.alpha == AlphaMode::Premultiplied ? GUID_WICPixelFormat32bppPBGRA
                                                              : GUID_WICPixelFormat32bppBGRA;
            return S_OK;
        }

        // Eine Feinheit steht in keinem Targa, nur ein Seitenverhältnis.
        IFACEMETHODIMP GetResolution(double* x, double* y) override
        {
            if (x == nullptr || y == nullptr)
                return E_INVALIDARG;
            *x = *y = 96.0;
            return S_OK;
        }

        IFACEMETHODIMP CopyPalette(IWICPalette*) override
        {
            return WINCODEC_ERR_PALETTEUNAVAILABLE;
        }

        IFACEMETHODIMP CopyPixels(const WICRect* rect, UINT stride, UINT size,
                                  BYTE* target) override
        {
            if (target == nullptr)
                return E_INVALIDARG;

            const WICRect all = { 0, 0, static_cast<INT>(info_.width),
                                  static_cast<INT>(info_.height) };
            const WICRect part = rect != nullptr ? *rect : all;
            if (part.X < 0 || part.Y < 0 || part.Width <= 0 || part.Height <= 0 ||
                part.X > all.Width - part.Width || part.Y > all.Height - part.Height)
            {
                return E_INVALIDARG;
            }

            const size_t rowBytes = static_cast<size_t>(part.Width) * kBytesPerPixel;
            if (stride < rowBytes)
                return E_INVALIDARG;
            if (static_cast<ULONGLONG>(stride) * (part.Height - 1) + rowBytes > size)
                return WINCODEC_ERR_INSUFFICIENTBUFFER;

            const HRESULT hr = EnsurePixels();
            if (FAILED(hr))
                return hr;

            for (INT row = 0; row < part.Height; ++row)
            {
                const size_t from =
                    static_cast<size_t>(part.Y + row) * info_.width + static_cast<size_t>(part.X);
                std::memcpy(target + static_cast<size_t>(row) * stride, pixels_.data() + from,
                            rowBytes);
            }
            return S_OK;
        }

        IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** reader) override
        {
            if (reader != nullptr)
                *reader = nullptr;
            return WINCODEC_ERR_UNSUPPORTEDOPERATION;
        }

        IFACEMETHODIMP GetColorContexts(UINT, IWICColorContext**, UINT* actual) override
        {
            if (actual == nullptr)
                return E_INVALIDARG;
            *actual = 0;
            return S_OK;
        }

        IFACEMETHODIMP GetThumbnail(IWICBitmapSource** thumbnail) override
        {
            if (thumbnail != nullptr)
                *thumbnail = nullptr;
            return WINCODEC_ERR_CODECNOTHUMBNAIL;
        }

    private:
        HRESULT EnsurePixels()
        {
            if (!pixels_.empty())
                return S_OK;

            // Über die Grenze einer COM-Methode darf keine Ausnahme hinaus.
            HRESULT hr = E_OUTOFMEMORY;
            try
            {
                hr = DecodePixels(path_, info_, pixels_);
            }
            catch (const std::bad_alloc&)
            {
            }
            if (FAILED(hr))
                pixels_.clear();
            return hr;
        }

        std::wstring path_;
        TgaInfo info_;
        std::vector<uint32_t> pixels_;
    };

    class TgaDecoder : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IWICBitmapDecoder>
    {
    public:
        TgaDecoder(const std::wstring& path, const TgaInfo& info) : path_(path), info_(info) {}

        // Geöffnet wird ausschließlich über OpenDecoder; diese beiden sind der
        // Weg, auf dem WIC einen eingetragenen Decoder befragt und füttert.
        IFACEMETHODIMP QueryCapability(IStream*, DWORD* capability) override
        {
            if (capability != nullptr)
                *capability = 0;
            return WINCODEC_ERR_UNSUPPORTEDOPERATION;
        }

        IFACEMETHODIMP Initialize(IStream*, WICDecodeOptions) override
        {
            return WINCODEC_ERR_WRONGSTATE;
        }

        IFACEMETHODIMP GetContainerFormat(GUID* format) override
        {
            if (format == nullptr)
                return E_INVALIDARG;
            *format = kContainerFormatTga;
            return S_OK;
        }

        IFACEMETHODIMP GetDecoderInfo(IWICBitmapDecoderInfo** info) override
        {
            if (info != nullptr)
                *info = nullptr;
            return WINCODEC_ERR_COMPONENTNOTFOUND;
        }

        IFACEMETHODIMP CopyPalette(IWICPalette*) override
        {
            return WINCODEC_ERR_PALETTEUNAVAILABLE;
        }

        IFACEMETHODIMP GetMetadataQueryReader(IWICMetadataQueryReader** reader) override
        {
            if (reader != nullptr)
                *reader = nullptr;
            return WINCODEC_ERR_UNSUPPORTEDOPERATION;
        }

        IFACEMETHODIMP GetPreview(IWICBitmapSource** preview) override
        {
            if (preview != nullptr)
                *preview = nullptr;
            return WINCODEC_ERR_UNSUPPORTEDOPERATION;
        }

        IFACEMETHODIMP GetColorContexts(UINT, IWICColorContext**, UINT* actual) override
        {
            if (actual == nullptr)
                return E_INVALIDARG;
            *actual = 0;
            return S_OK;
        }

        IFACEMETHODIMP GetThumbnail(IWICBitmapSource** thumbnail) override
        {
            if (thumbnail != nullptr)
                *thumbnail = nullptr;
            return WINCODEC_ERR_CODECNOTHUMBNAIL;
        }

        IFACEMETHODIMP GetFrameCount(UINT* count) override
        {
            if (count == nullptr)
                return E_INVALIDARG;
            *count = 1;
            return S_OK;
        }

        IFACEMETHODIMP GetFrame(UINT index, IWICBitmapFrameDecode** frame) override
        {
            if (frame == nullptr)
                return E_INVALIDARG;
            *frame = nullptr;
            if (index != 0)
                return WINCODEC_ERR_FRAMEMISSING;

            const ComPtr<TgaFrame> created = Microsoft::WRL::Make<TgaFrame>(path_, info_);
            if (!created)
                return E_OUTOFMEMORY;
            return created.CopyTo(frame);
        }

    private:
        std::wstring path_;
        TgaInfo info_;
    };

    HRESULT OpenTga(const std::wstring& path, IWICBitmapDecoder** decoder)
    {
        FileReader reader;
        HRESULT hr = reader.Open(path);
        if (FAILED(hr))
            return hr;

        TgaInfo info;
        hr = ReadInfo(reader, info);
        if (FAILED(hr))
            return hr;

        const ComPtr<TgaDecoder> created = Microsoft::WRL::Make<TgaDecoder>(path, info);
        if (!created)
            return E_OUTOFMEMORY;
        return created.CopyTo(decoder);
    }
}

HRESULT OpenDecoder(IWICImagingFactory* factory, const std::wstring& path,
                    IWICBitmapDecoder** decoder)
{
    // Bei dieser Endung kommt der eigene Decoder zuerst, nicht erst nach einem
    // Fehlschlag von WIC. Das gewöhnlichste Targa überhaupt -- Echtfarben, ohne
    // Kompression -- beginnt nämlich mit 00 00 02 00, und genau das ist die
    // Signatur eines Mauszeigers (.cur): WIC erkennt das Format nicht etwa
    // nicht, es erkennt das falsche.
    //
    // Passt der Kopf nicht zu einem Targa, geht die Datei doch an WIC; ein PNG,
    // das nur falsch benannt ist, wird also weiterhin angezeigt.
    if (CompareStringOrdinal(PathFindExtensionW(path.c_str()), -1, kTgaExtension, -1, TRUE) ==
        CSTR_EQUAL)
    {
        const HRESULT hr = OpenTga(path, decoder);
        if (hr != WINCODEC_ERR_UNKNOWNIMAGEFORMAT)
            return hr;
    }

    return factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, decoder);
}
