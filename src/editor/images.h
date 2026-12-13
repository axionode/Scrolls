#pragma once
// Pictures on Windows (ADR-0012): WIC decoding of every format the system knows, Direct2D bitmaps, clipboard.
#include <windows.h>
#include <d2d1_1.h>
#include <wrl/client.h>

#include <string>

#include "doc/model.h"
#include "formats/image.h"

namespace sc::editor {

using Microsoft::WRL::ComPtr;

// Any picture (PNG, JPEG, GIF, BMP, TIFF, WebP and HEIC with the codec, ICO) to straight RGBA.
bool decodeImage(const Bytes& data, img::Rgba& out);
// Into the media store: PNG stays, JPEG loses EXIF/XMP (a rotated photo is turned upright first), the rest becomes PNG.
bool toMedia(const Bytes& data, doc::Media& out);
Bytes encodeJpeg(const img::Rgba& im, float quality = 0.92f);
// A Direct2D bitmap of a stored picture (premultiplied BGRA). Huge pictures are scaled down to maxSide.
ComPtr<ID2D1Bitmap1> makeBitmap(ID2D1DeviceContext* dc, const doc::Media& m, int maxSide = 4096);
ComPtr<ID2D1Bitmap1> makeBitmap(ID2D1DeviceContext* dc, const img::Rgba& im);
// Picture on the clipboard ("PNG", CF_DIBV5, CF_DIB) as PNG bytes.
bool clipboardImage(HWND owner, Bytes& png);
bool clipboardHasImage();
// Opens the file and returns its bytes (pictures, facsimile scans).
bool readFileBytes(const std::wstring& path, Bytes& out);

}  // namespace sc::editor
