#include "pdf_document.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
int checks = 0;
void require(bool condition, const char* message)
{
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
}

int main(int argc, char** argv)
{
    try {
        require(argc == 2, "fixture directory required");
        const std::string dir = std::string(argv[1]) + "/";
        using Document = freej::PdfDocument;
        using Error = Document::Error;
        Document document;
        Error error = Error::None;
        require(document.pageCount() == 0 && document.pageInfo().number == 0, "initially closed");
        require(!document.selectPage(1, error) && error == Error::NotOpen, "closed selection error");
        require(document.open(dir + "mixed-slides.pdf", error) && error == Error::None, "mixed deck opens");
        require(document.pageCount() == 6, "six pages");
        require(document.pageInfo().number == 1, "opens on first page");
        const double geometry[][5] = {{0, 0, 320, 180, 0}, {0, 0, 120, 200, 0},
            {20, 30, 240, 135, 0}, {20, 30, 240, 135, 90},
            {20, 30, 240, 135, 180}, {20, 30, 240, 135, 270}};
        for (int number = 1; number <= 6; ++number) {
            require(document.selectPage(number, error) && error == Error::None, "valid selection");
            const auto info = document.pageInfo();
            const auto& expected = geometry[number - 1];
            require(info.number == number, "one-based selected page");
            require(info.cropX == expected[0] && info.cropY == expected[1] &&
                    info.cropWidth == expected[2] && info.cropHeight == expected[3], "selected CropBox");
            require(info.rotation == expected[4], "intrinsic rotation");
        }
        for (int number : {-1, 0, 7}) {
            require(!document.selectPage(number, error) && error == Error::OutOfRange, "reject bounds");
            require(document.pageInfo().number == 6 && document.pageCount() == 6, "selection failure preserves state");
        }
        const std::pair<const char*, Error> failures[] = {
            {"absent.pdf", Error::Missing}, {"truncated.pdf", Error::UnreadableOrMalformed},
            {"password-required.pdf", Error::Locked}, {".", Error::UnreadableOrMalformed}};
        for (const auto& failure : failures) {
            require(!document.open(dir + failure.first, error) && error == failure.second, "distinct open failure");
            require(document.pageCount() == 6 && document.pageInfo().number == 6, "failed replacement preserves active deck");
            require(document.selectPage(1, error) && document.selectPage(6, error), "old deck remains usable");
        }
        require(document.open(dir + "two-pages.pdf", error) && error == Error::None, "reopen after failures");
        require(document.pageCount() == 2 && document.pageInfo().number == 1, "replacement resets count and selection");
        require(document.selectPage(2, error) && document.pageInfo().cropWidth == 79 &&
                document.pageInfo().cropHeight == 113, "replacement last page");
        document.close();
        document.close();
        require(document.pageCount() == 0 && document.pageInfo().number == 0, "idempotent close");
        require(document.open(dir + "mixed-slides.pdf", error), "open after close");
        std::cout << "pdf-document-open: " << checks << " assertions passed\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "pdf-document-open assertion " << checks << ": " << exception.what() << '\n';
        return 1;
    }
}
