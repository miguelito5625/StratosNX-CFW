#pragma once

namespace xciflow {

enum class ArtStyle {
    Cartridge,  // 320x448 Nintendo Switch physical cartridge sprite
    SquareIcon, // 256x256 square icon for installed apps & NROs
    BoxCase,    // 280x454 official Nintendo Switch retail game case
    WiiChannel, // 288x162 (16:9) optimized Wii Channel thumbnail for 4x3 grid
};

} // namespace xciflow
