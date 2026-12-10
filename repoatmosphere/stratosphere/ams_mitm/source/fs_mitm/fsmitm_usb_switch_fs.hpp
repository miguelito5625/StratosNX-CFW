/*
 * fsmitm_usb_switch_fs.hpp — Capa UnionFS / Overlay transparente de microSD + USB
 * para ejecutar aplicaciones homebrew y ports pesados directamente desde USB (sin copiarlos a SD).
 */
#pragma once
#include <stratosphere.hpp>
#include <memory>

namespace ams::mitm::fs {

    /* Envuelve el IFileSystem real de la microSD con un overlay transparente de 3 capas:
     *   1) microSD real (prioridad maxima; carpetas de sistema y apps SD intactas)
     *   2) Overlay Copy-on-Write en microSD (/atmosphere/vgc_usb_overlay) para saves/configs pequenos de ports USB
     *   3) Volumenes USB NTFS/exFAT montados (lectura directa cero-copia de /switch y carpetas de datos de ports)
     */
    std::shared_ptr<ams::fs::fsa::IFileSystem> CreateUsbSwitchOverlayFileSystem(
        std::unique_ptr<ams::fs::fsa::IFileSystem> sd_fs,
        std::shared_ptr<::Service> fwd_keepalive = nullptr);

}
