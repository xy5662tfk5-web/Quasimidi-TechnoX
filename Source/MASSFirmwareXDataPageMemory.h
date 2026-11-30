#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace technox {

// Byte-addressed 8051 XDATA space split into 256 P2-selected pages.
// MOVX @R0 uses P2 as the page and R0 as the low-byte offset; incrementing
// R0 wraps within the same page. This is writable IC4 work memory, separate
// from the read-only IC51 C000-FFFF boot image and from the unknown DSP ROM.
class MASSFirmwareXDataPageMemory {
public:
    static constexpr std::size_t kPageCount = 256u;
    static constexpr std::size_t kPageSize = 256u;
    static constexpr std::size_t kSize = kPageCount * kPageSize;

    void clear(std::uint8_t value = 0u) noexcept {
        for (auto& page : pages_)
            page.fill(value);
        bytesWritten_ = 0u;
    }

    std::uint8_t read(std::uint8_t page, std::uint8_t offset) const noexcept {
        return pages_[page][offset];
    }

    void write(std::uint8_t page, std::uint8_t offset,
               std::uint8_t value) noexcept {
        pages_[page][offset] = value;
        ++bytesWritten_;
    }

    // Writes a byte sequence as repeated MOVX @R0 / INC R0 operations.
    // The low offset wraps modulo 256; the P2 page never changes implicitly.
    void writePageBytes(std::uint8_t page, std::uint8_t offset,
                        const std::uint8_t* bytes,
                        std::size_t count) noexcept {
        if (bytes == nullptr)
            return;
        for (std::size_t i = 0; i < count; ++i) {
            const auto low = static_cast<std::uint8_t>(
                static_cast<unsigned>(offset) + static_cast<unsigned>(i));
            write(page, low, bytes[i]);
        }
    }

    void writeRecord(std::uint8_t page, std::uint8_t offset,
                     const std::array<std::uint8_t, 4>& record) noexcept {
        writePageBytes(page, offset, record.data(), record.size());
    }

    std::uint64_t bytesWritten() const noexcept { return bytesWritten_; }

private:
    std::array<std::array<std::uint8_t, kPageSize>, kPageCount> pages_{};
    std::uint64_t bytesWritten_ = 0u;
};

} // namespace technox
