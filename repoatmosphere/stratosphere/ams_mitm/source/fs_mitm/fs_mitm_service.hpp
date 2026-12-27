/*
 * Copyright (c) Atmosphère-NX
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#pragma once
#include <stratosphere.hpp>
#include <stratosphere/fssrv/fssrv_interface_adapters.hpp>
#include "fsmitm_vgc.hpp"
#include "fsmitm_usb.hpp"
#include "fsmitm_sdmon.hpp"

#define AMS_FS_MITM_INTERFACE_INFO(C, H)                                                                                                                                                                                                                                                                                                                   \
    AMS_SF_METHOD_INFO(C, H,   2, Result, OpenDataFileSystemByCurrentProcess,          (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out),                                                                                                            (out))                                                                                    \
    AMS_SF_METHOD_INFO(C, H,   7, Result, OpenFileSystemWithPatch,                     (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, ncm::ProgramId program_id, u32 file_system_proxy_type),                                                     (out, program_id, file_system_proxy_type),                           hos::Version_2_0_0)  \
    AMS_SF_METHOD_INFO(C, H,   8, Result, OpenFileSystemWithIdObsolete,                (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, const fssrv::sf::Path &path, ncm::ProgramId program_id, u32 file_system_proxy_type),                        (out, path, program_id, file_system_proxy_type),                     hos::Version_2_0_0)  \
    AMS_SF_METHOD_INFO(C, H,   9, Result, OpenDataFileSystemByProgramId,               (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, ncm::ProgramId program_id),                                                                                  (out, program_id),                                                   hos::Version_3_0_0)  \
    AMS_SF_METHOD_INFO(C, H,  10, Result, OpenFileSystemWithId,                        (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, const fssrv::sf::Path &path, u8 content_attributes, ncm::ProgramId program_id, u32 file_system_proxy_type), (out, path, content_attributes, program_id, file_system_proxy_type), hos::Version_16_0_0) \
    AMS_SF_METHOD_INFO(C, H,  18, Result, OpenSdCardFileSystem,                        (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out),                                                                                                            (out))                                                                                    \
    AMS_SF_METHOD_INFO(C, H,  30, Result, OpenGameCardStorage,                         (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, u32 handle, u32 partition),                                                                                    (out, handle, partition))                                                                 \
    AMS_SF_METHOD_INFO(C, H,  31, Result, OpenGameCardFileSystem,                      (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, u32 handle, u32 partition),                                                                                 (out, handle, partition))                                                                 \
    AMS_SF_METHOD_INFO(C, H,  51, Result, OpenSaveDataFileSystem,                      (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, u8 space_id, const ams::fs::SaveDataAttribute &attribute),                                                  (out, space_id, attribute))                                                               \
    AMS_SF_METHOD_INFO(C, H,  12, Result, OpenBisStorage,                              (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, u32 bis_partition_id),                                                                                         (out, bis_partition_id))                                                                  \
    AMS_SF_METHOD_INFO(C, H, 200, Result, OpenDataStorageByCurrentProcess,             (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out),                                                                                                               (out))                                                                                    \
    AMS_SF_METHOD_INFO(C, H, 201, Result, OpenDataStorageByProgramId,                  (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, ncm::ProgramId program_id),                                                                                    (out, program_id),                                                   hos::Version_3_0_0)  \
    AMS_SF_METHOD_INFO(C, H, 202, Result, OpenDataStorageByDataId,                     (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, ncm::DataId data_id, u8 storage_id),                                                                           (out, data_id, storage_id))                                                               \
    AMS_SF_METHOD_INFO(C, H, 204, Result, OpenDataFileSystemWithProgramIndex,          (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, u8 program_index),                                                                                           (out, program_index),                                                hos::Version_7_0_0)  \
    AMS_SF_METHOD_INFO(C, H, 205, Result, OpenDataStorageWithProgramIndex,             (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, u8 program_index),                                                                                             (out, program_index),                                                hos::Version_7_0_0)  \
    AMS_SF_METHOD_INFO(C, H, 206, Result, OpenDataStorageByPath,                       (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, const fssrv::sf::Path &path, u8 content_attributes, u32 file_system_proxy_type),                               (out, path, content_attributes, file_system_proxy_type),             hos::Version_13_0_0) \
    AMS_SF_METHOD_INFO(C, H, 210, Result, OpenDataStorageByCurrentProcessForBatchRead, (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out),                                                                                                   (out),                                                               hos::Version_23_0_0) \
    AMS_SF_METHOD_INFO(C, H, 211, Result, OpenDataStorageByProgramIdForBatchRead,      (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out, ncm::ProgramId program_id),                                                                        (out, program_id),                                                   hos::Version_23_0_0) \
    AMS_SF_METHOD_INFO(C, H, 212, Result, OpenDataStorageWithProgramIndexForBatchRead, (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out, u8 program_index),                                                                                 (out, program_index),                                                hos::Version_23_0_0) \
    AMS_SF_METHOD_INFO(C, H, 213, Result, OpenDataStorageByPathForBatchRead,           (sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out, const fssrv::sf::Path &path, u8 content_attributes, u32 file_system_proxy_type),                   (out, path, content_attributes, file_system_proxy_type),             hos::Version_23_0_0) \
    AMS_SF_METHOD_INFO(C, H, 400, Result, OpenDeviceOperator,                          (sf::Out<sf::SharedPointer<ams::mitm::fs::vgc::IVgcDeviceOperator>> out),                                                                                                        (out))                                                                                    \
    AMS_SF_METHOD_INFO(C, H, 501, Result, OpenGameCardDetectionEventNotifier,          (sf::Out<sf::SharedPointer<ams::fssrv::sf::IEventNotifier>> out),                                                                                                                (out))                                                                                    \
    AMS_SF_METHOD_INFO(C, H, 606, Result, GetRightsId,                                 (sf::Out<ams::fs::RightsId> out, ncm::ProgramId program_id, ncm::StorageId storage_id),                                                                                  (out, program_id, storage_id),                                       hos::Version_2_0_0)  \
    AMS_SF_METHOD_INFO(C, H, 610, Result, GetRightsIdAndKeyGenerationByPath,           (sf::Out<u8> out_key_generation, sf::Out<ams::mitm::fs::vgc::AlignedRightsId> out_rights_id, const fssrv::sf::Path &path, u8 content_attributes),                              (out_key_generation, out_rights_id, path, content_attributes),       hos::Version_16_0_0) \
    AMS_SF_METHOD_INFO(C, H, 618, Result, GetProgramId,                                (sf::Out<ncm::ProgramId> out_program_id, const fssrv::sf::Path &path, u8 content_attributes),                                                                         (out_program_id, path, content_attributes),                          hos::Version_17_0_0) \
    AMS_SF_METHOD_INFO(C, H, 810, Result, RegisterProgramIndexMapInfo,                 (const sf::InBuffer &info_buffer, s32 info_count),                                                                                                                        (info_buffer, info_count),                                           hos::Version_7_0_0)  \
    AMS_SF_METHOD_INFO(C, H,1007, Result, RegisterUpdatePartition,                     (),                                                                                                                                                                        (),                                                                  hos::Version_4_0_0)  \
    AMS_SF_METHOD_INFO(C, H,1008, Result, OpenRegisteredUpdatePartition,               (sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out),                                                                                                            (out),                                                               hos::Version_4_0_0)


AMS_SF_DEFINE_MITM_INTERFACE(ams::mitm::fs, IFsMitmInterface, AMS_FS_MITM_INTERFACE_INFO, 0x7DF34ED2)

namespace ams::mitm::fs {

    class FsMitmService  : public sf::MitmServiceImplBase {
        private:
            sdmon::ScopedFspSession m_sdmon_session;
        public:
            FsMitmService(std::shared_ptr<::Service> &&s, const sm::MitmProcessInfo &c)
                : sf::MitmServiceImplBase(std::move(s), c), m_sdmon_session(c.program_id.value) {}
        public:
            static constexpr ALWAYS_INLINE bool ShouldMitmProgramId(const ncm::ProgramId program_id) {
                /* We want to mitm everything that isn't a system-module. */
                if (!ncm::IsSystemProgramId(program_id)) {
                    return true;
                }

                /* We want to mitm ns, to intercept SD card requests and program index map info registration. */
                if (program_id == ncm::SystemProgramId::Ns) {
                    return true;
                }

                /* We want to mitm settings, to intercept CAL0. */
                if (program_id == ncm::SystemProgramId::Settings) {
                    return true;
                }

                /* We want to mitm sdb, to support sd-romfs redirection of common system archives (like system font, etc). */
                /* NOTE: In 16.0.0+, this was moved to glue. */
                if (program_id == ncm::SystemProgramId::Sdb || program_id == ncm::SystemProgramId::Glue) {
                    return true;
                }

                /* We want to mitm ncm, loader and am (0x1E), to support virtual gamecard mounting and launch. */
                if (program_id == ncm::SystemProgramId::Ncm ||
                    program_id == ncm::SystemProgramId::Loader ||
                    program_id.value == 0x010000000000001Eul) {
                    return true;
                }

                return false;
            }

            static bool ShouldMitm(const sm::MitmProcessInfo &client_info) {
                static std::atomic_bool has_launched_qlaunch = false;

                /* TODO: intercepting everything seems to cause issues with sleep mode, for some reason. */
                /* Figure out why, and address it. */
                /* TODO: This may be because pre-rewrite code really mismanaged domain objects in a way that would cause bad things. */
                /* Need to verify if this is fixed now. */
                if (client_info.program_id == ncm::SystemAppletId::Qlaunch || client_info.program_id == ncm::SystemAppletId::MaintenanceMenu) {
                    has_launched_qlaunch = true;
                    vgc::usb::NotifyQlaunchReady();
                    sdmon::NotifyQlaunchReady();
                }

                /* Bypass total de fs.mitm para gestores independientes (ej. Tinfoil 050000BADDAD0000):
                 * no usan LayeredFS, VGC ni overlay USB de ports, y hablar directo con fsp-srv nativo
                 * elimina por completo cualquier contencion de hilos/locks al pulsar HOME. */
                if (client_info.program_id.value == 0x050000BADDAD0000ULL) {
                    vgc::RecordShouldMitmQuery(client_info.program_id.value, false);
                    return false;
                }

                const bool allow = has_launched_qlaunch || ShouldMitmProgramId(client_info.program_id);
                vgc::RecordShouldMitmQuery(client_info.program_id.value, allow);
                return allow;
            }
        public:
            /* Overridden commands. */
            Result OpenDataFileSystemByCurrentProcess(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out);
            Result OpenFileSystemWithPatch(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, ncm::ProgramId program_id, u32 file_system_proxy_type);
            Result OpenFileSystemWithIdObsolete(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, const fssrv::sf::Path &path, ncm::ProgramId program_id, u32 file_system_proxy_type);
            Result OpenDataFileSystemByProgramId(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, ncm::ProgramId program_id);
            Result OpenFileSystemWithId(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, const fssrv::sf::Path &path, u8 content_attributes, ncm::ProgramId program_id, u32 file_system_proxy_type);
            Result OpenSdCardFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out);
            Result OpenGameCardStorage(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, u32 handle, u32 partition);
            Result OpenGameCardFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, u32 handle, u32 partition);
            Result OpenSaveDataFileSystem(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, u8 space_id, const ams::fs::SaveDataAttribute &attribute);
            Result OpenBisStorage(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, u32 bis_partition_id);
            Result OpenDataStorageByCurrentProcess(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out);
            Result OpenDataStorageByProgramId(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, ncm::ProgramId program_id);
            Result OpenDataStorageByDataId(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, ncm::DataId data_id, u8 storage_id);
            Result OpenDataFileSystemWithProgramIndex(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out, u8 program_index);
            Result OpenDataStorageWithProgramIndex(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, u8 program_index);
            Result OpenDataStorageByPath(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorage>> out, const fssrv::sf::Path &path, u8 content_attributes, u32 file_system_proxy_type);
            Result OpenDataStorageByCurrentProcessForBatchRead(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out);
            Result OpenDataStorageByProgramIdForBatchRead(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out, ncm::ProgramId program_id);
            Result OpenDataStorageWithProgramIndexForBatchRead(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out, u8 program_index);
            Result OpenDataStorageByPathForBatchRead(sf::Out<sf::SharedPointer<ams::fssrv::sf::IStorageForBatchRead>> out, const fssrv::sf::Path &path, u8 content_attributes, u32 file_system_proxy_type);
            Result OpenDeviceOperator(sf::Out<sf::SharedPointer<ams::mitm::fs::vgc::IVgcDeviceOperator>> out);
            Result OpenGameCardDetectionEventNotifier(sf::Out<sf::SharedPointer<ams::fssrv::sf::IEventNotifier>> out);
            Result GetRightsId(sf::Out<ams::fs::RightsId> out, ncm::ProgramId program_id, ncm::StorageId storage_id);
            Result GetRightsIdAndKeyGenerationByPath(sf::Out<u8> out_key_generation, sf::Out<ams::mitm::fs::vgc::AlignedRightsId> out_rights_id, const fssrv::sf::Path &path, u8 content_attributes);
            Result GetProgramId(sf::Out<ncm::ProgramId> out_program_id, const fssrv::sf::Path &path, u8 content_attributes);
            Result RegisterProgramIndexMapInfo(const sf::InBuffer &info_buffer, s32 info_count);
            Result RegisterUpdatePartition();
            Result OpenRegisteredUpdatePartition(sf::Out<sf::SharedPointer<ams::fssrv::sf::IFileSystem>> out);
    };
    static_assert(IsIFsMitmInterface<FsMitmService>);

}
