#pragma once
// Text recognition for scanned pages (ADR-0025): Windows.Media.Ocr, built into Windows 10 and 11, works offline with
// the languages installed in Windows. Nothing is downloaded and nothing leaves the computer. Plain Win32: the few
// WinRT interfaces are declared by hand, like Windows.Data.Pdf in pdfrender.cpp. Recognition runs on the thread pool;
// the caller polls, so the window stays responsive.
#include <windows.h>

#include <memory>
#include <string>
#include <vector>

namespace sc::editor {

struct OcrWord {
    float x = 0, y = 0, w = 0, h = 0;   // pixels of the image given to start()
    std::wstring text;
};
struct OcrLine {
    std::vector<OcrWord> words;
};

class Ocr {
public:
    Ocr();
    ~Ocr();
    // creates the engine for the languages of the user's profile; false when Windows has no OCR language
    bool ready();
    // bgra: premultiplied 32-bit BGRA rows, stride w*4. Starts recognition and returns at once.
    bool start(const uint8_t* bgra, int w, int h);
    // 0 still running, 1 done (lines filled), -1 failed
    int poll();
    std::vector<OcrLine> lines;
    int maxDimension() const { return maxDim_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool tried_ = false, ok_ = false;
    int maxDim_ = 4096;
};

}  // namespace sc::editor
