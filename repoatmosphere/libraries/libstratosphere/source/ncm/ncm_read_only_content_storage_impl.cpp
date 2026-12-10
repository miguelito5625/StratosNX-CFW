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
#include <stratosphere.hpp>
#include "ncm_read_only_content_storage_impl.hpp"
#include "ncm_fs_utils.hpp"

namespace ams::fs {
    Result GetRightsIdViaFreshFsp(RightsId *out, u8 *out_key_generation, const char *path, ContentAttributes attr);
    Result GetProgramIdViaFreshFsp(u64 *out_program_id, const char *path, ContentAttributes attr);
    namespace impl {
        void VgcNcmDiagLog(const char *fmt, ...);
    }
}

namespace ams::ncm {

    namespace {

        void FormatCidHex(char out[33], const ContentId &id) {
            static constexpr char kHex[] = "0123456789abcdef";
            u8 raw[16] = {};
            static_assert(sizeof(ContentId) == sizeof(raw));
            std::memcpy(raw, std::addressof(id), sizeof(raw));
            for (size_t i = 0; i < 16; i++) {
                out[i * 2]     = kHex[(raw[i] >> 4) & 0xF];
                out[i * 2 + 1] = kHex[raw[i] & 0xF];
            }
            out[32] = '\0';
        }

        void MakeContentPath(PathString *out, ContentId id, MakeContentPathFunction func, const char *root_path) {
            return func(out, id, root_path);
        }

        void MakeGameCardContentMetaPath(PathString *out, ContentId id, MakeContentPathFunction func, const char *root_path) {
            /* Determine the content path. */
            PathString path;
            func(std::addressof(path), id, root_path);

            /* Substitute the .nca extension with .cmnt.nca. */
            *out = path.MakeSubString(0, path.GetLength() - 4);
            out->Append(".cnmt.nca");
        }

        Result OpenContentIdFileImpl(fs::FileHandle *out, ContentId id, MakeContentPathFunction func, const char *root_path) {
            PathString path;
            MakeContentPath(std::addressof(path), id, func, root_path);

            /* Open the content file. */
            /* If absent, make the path for game card content meta and open again. */
            R_TRY_CATCH(fs::OpenFile(out, path, fs::OpenMode_Read)) {
                R_CATCH(fs::ResultPathNotFound) {
                    MakeGameCardContentMetaPath(std::addressof(path), id, func, root_path);
                    R_TRY(fs::OpenFile(out, path, fs::OpenMode_Read));
                }
            } R_END_TRY_CATCH;

            R_SUCCEED();
        }

    }

    Result ReadOnlyContentStorageImpl::Initialize(const char *path, MakeContentPathFunction content_path_func) {
        R_TRY(this->EnsureEnabled());
        m_root_path.Assign(path);
        m_make_content_path_func = content_path_func;
        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::GeneratePlaceHolderId(sf::Out<PlaceHolderId> out) {
        AMS_UNUSED(out);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::CreatePlaceHolder(PlaceHolderId placeholder_id, ContentId content_id, s64 size) {
        AMS_UNUSED(placeholder_id, content_id, size);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::DeletePlaceHolder(PlaceHolderId placeholder_id) {
        AMS_UNUSED(placeholder_id);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::HasPlaceHolder(sf::Out<bool> out, PlaceHolderId placeholder_id) {
        AMS_UNUSED(out, placeholder_id);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::WritePlaceHolder(PlaceHolderId placeholder_id, s64 offset, const sf::InBuffer &data) {
        AMS_UNUSED(placeholder_id, offset, data);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::Register(PlaceHolderId placeholder_id, ContentId content_id) {
        AMS_UNUSED(placeholder_id, content_id);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::Delete(ContentId content_id) {
        AMS_UNUSED(content_id);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::Has(sf::Out<bool> out, ContentId content_id) {
        R_TRY(this->EnsureEnabled());

        /* Make the content path. */
        PathString content_path;
        MakeContentPath(std::addressof(content_path), content_id, m_make_content_path_func, m_root_path);

        /* Check if the file exists. */
        bool has = false;
        Result rc = fs::HasFile(std::addressof(has), content_path);

        /* If the file is absent, make the path for game card content meta and check presence again. */
        if (R_SUCCEEDED(rc) && !has) {
            MakeGameCardContentMetaPath(std::addressof(content_path), content_id, m_make_content_path_func, m_root_path);
            rc = fs::HasFile(std::addressof(has), content_path);
        }

        char cid_hex[33];
        FormatCidHex(cid_hex, content_id);
        fs::impl::VgcNcmDiagLog("[ncm][GC-CS] Has(%s) -> rc=0x%X has=%d", cid_hex, rc.GetValue(), has ? 1 : 0);
        R_TRY(rc);

        out.SetValue(has);
        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::GetPath(sf::Out<Path> out, ContentId content_id) {
        R_TRY(this->EnsureEnabled());

        /* Make the path for game card content meta. */
        PathString content_path;
        MakeGameCardContentMetaPath(std::addressof(content_path), content_id, m_make_content_path_func, m_root_path);

        /* Check if the file exists. */
        bool has_file;
        R_TRY(fs::HasFile(std::addressof(has_file), content_path));

        /* If the file is absent, make the path for regular content. */
        if (!has_file) {
            MakeContentPath(std::addressof(content_path), content_id, m_make_content_path_func, m_root_path);
        }

        /* Substitute mount name with the common mount name. */
        Path common_path;
        const Result rc = fs::ConvertToFsCommonPath(common_path.str, sizeof(common_path.str), content_path);
        char cid_hex[33];
        FormatCidHex(cid_hex, content_id);
        fs::impl::VgcNcmDiagLog("[ncm][GC-CS] GetPath(%s) -> rc=0x%X '%s'", cid_hex, rc.GetValue(), R_SUCCEEDED(rc) ? common_path.str : "");
        R_TRY(rc);

        out.SetValue(common_path);
        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::GetPlaceHolderPath(sf::Out<Path> out, PlaceHolderId placeholder_id) {
        AMS_UNUSED(out, placeholder_id);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::CleanupAllPlaceHolder() {
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::ListPlaceHolder(sf::Out<s32> out_count, const sf::OutArray<PlaceHolderId> &out_buf) {
        AMS_UNUSED(out_count, out_buf);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::GetContentCount(sf::Out<s32> out_count) {
        AMS_UNUSED(out_count);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::ListContentId(sf::Out<s32> out_count, const sf::OutArray<ContentId> &out_buf, s32 offset) {
        AMS_UNUSED(out_count, out_buf, offset);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::GetSizeFromContentId(sf::Out<s64> out_size, ContentId content_id) {
        R_TRY(this->EnsureEnabled());

        char cid_hex[33];
        FormatCidHex(cid_hex, content_id);

        /* Open the file for the content id. */
        fs::FileHandle file;
        const Result open_rc = OpenContentIdFileImpl(std::addressof(file), content_id, m_make_content_path_func, m_root_path);
        if (R_FAILED(open_rc)) {
            fs::impl::VgcNcmDiagLog("[ncm][GC-CS] GetSize(%s) OPEN FAILED rc=0x%X", cid_hex, open_rc.GetValue());
            R_RETURN(open_rc);
        }
        ON_SCOPE_EXIT { fs::CloseFile(file); };

        /* Determine the file size. */
        s64 file_size = 0;
        const Result sz_rc = fs::GetFileSize(std::addressof(file_size), file);
        fs::impl::VgcNcmDiagLog("[ncm][GC-CS] GetSize(%s) -> rc=0x%X sz=%lld", cid_hex, sz_rc.GetValue(), static_cast<long long>(file_size));
        R_TRY(sz_rc);

        out_size.SetValue(file_size);
        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::DisableForcibly() {
        m_disabled = true;
        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::RevertToPlaceHolder(PlaceHolderId placeholder_id, ContentId old_content_id, ContentId new_content_id) {
        AMS_UNUSED(placeholder_id, old_content_id, new_content_id);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::SetPlaceHolderSize(PlaceHolderId placeholder_id, s64 size) {
        AMS_UNUSED(placeholder_id, size);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::ReadContentIdFile(const sf::OutBuffer &buf, ContentId content_id, s64 offset) {
        /* Ensure offset is valid. */
        R_UNLESS(offset >= 0, ncm::ResultInvalidOffset());
        R_TRY(this->EnsureEnabled());

        char cid_hex[33];
        FormatCidHex(cid_hex, content_id);

        /* Open the file for the content id. */
        fs::FileHandle file;
        const Result open_rc = OpenContentIdFileImpl(std::addressof(file), content_id, m_make_content_path_func, m_root_path);
        if (R_FAILED(open_rc)) {
            fs::impl::VgcNcmDiagLog("[ncm][GC-CS] ReadFile(%s, off=0x%llX, sz=%zu) OPEN FAILED rc=0x%X",
                                    cid_hex, static_cast<unsigned long long>(offset), buf.GetSize(), open_rc.GetValue());
            R_RETURN(open_rc);
        }
        ON_SCOPE_EXIT { fs::CloseFile(file); };

        /* Read from the given offset up to the given size. */
        const Result rd_rc = fs::ReadFile(file, offset, buf.GetPointer(), buf.GetSize());
        fs::impl::VgcNcmDiagLog("[ncm][GC-CS] ReadFile(%s, off=0x%llX, sz=%zu) -> rc=0x%X",
                                cid_hex, static_cast<unsigned long long>(offset), buf.GetSize(), rd_rc.GetValue());
        R_TRY(rd_rc);

        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::GetRightsIdFromPlaceHolderIdDeprecated(sf::Out<ams::fs::RightsId> out_rights_id, PlaceHolderId placeholder_id) {
        AMS_UNUSED(out_rights_id, placeholder_id);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::GetRightsIdFromPlaceHolderIdDeprecated2(sf::Out<ncm::RightsId> out_rights_id, PlaceHolderId placeholder_id) {
        AMS_UNUSED(out_rights_id, placeholder_id);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::GetRightsIdFromPlaceHolderId(sf::Out<ncm::RightsId> out_rights_id, PlaceHolderId placeholder_id, fs::ContentAttributes attr) {
        AMS_UNUSED(out_rights_id, placeholder_id, attr);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::GetRightsIdFromContentIdDeprecated(sf::Out<ams::fs::RightsId> out_rights_id, ContentId content_id) {
        /* Obtain the regular rights id for the content id. */
        ncm::RightsId rights_id;
        R_TRY(this->GetRightsIdFromContentIdDeprecated2(std::addressof(rights_id), content_id));

        /* Output the fs rights id. */
        out_rights_id.SetValue(rights_id.id);
        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::GetRightsIdFromContentIdDeprecated2(sf::Out<ncm::RightsId> out_rights_id, ContentId content_id) {
        R_RETURN(this->GetRightsIdFromContentId(out_rights_id, content_id, fs::ContentAttributes_None));
    }

    Result ReadOnlyContentStorageImpl::GetRightsIdFromContentId(sf::Out<ncm::RightsId> out_rights_id, ContentId content_id, fs::ContentAttributes attr) {
        R_TRY(this->EnsureEnabled());

        /* Get the content path. */
        Path path;
        R_TRY(this->GetPath(std::addressof(path), content_id));

        /* Get the rights id (rutas @Gc pasan por la sesion fsp-srv fresca hacia fs.mitm). */
        ncm::RightsId rights_id{};
        Result rid_rc = ResultSuccess();
        if (std::strncmp(path.str, "@Gc", 3) == 0) {
            rid_rc = fs::GetRightsIdViaFreshFsp(std::addressof(rights_id.id), std::addressof(rights_id.key_generation), path.str, attr);
        } else {
            rid_rc = GetRightsId(std::addressof(rights_id), path, attr);
        }
        if (R_FAILED(rid_rc)) {
            char cid_hex[33];
            FormatCidHex(cid_hex, content_id);
            fs::impl::VgcNcmDiagLog("[ncm][GC-CS] GetRightsId(%s, '%s') FAILED rc=0x%X", cid_hex, path.str, rid_rc.GetValue());
            R_RETURN(rid_rc);
        }
        out_rights_id.SetValue(rights_id);

        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::WriteContentForDebug(ContentId content_id, s64 offset, const sf::InBuffer &data) {
        AMS_UNUSED(content_id, offset, data);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::GetFreeSpaceSize(sf::Out<s64> out_size) {
        out_size.SetValue(0);
        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::GetTotalSpaceSize(sf::Out<s64> out_size) {
        out_size.SetValue(0);
        R_SUCCEED();
    }

    Result ReadOnlyContentStorageImpl::FlushPlaceHolder() {
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::GetSizeFromPlaceHolderId(sf::Out<s64> out, PlaceHolderId placeholder_id) {
        AMS_UNUSED(out, placeholder_id);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::RepairInvalidFileAttribute() {
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::GetRightsIdFromPlaceHolderIdWithCache(sf::Out<ncm::RightsId> out_rights_id, PlaceHolderId placeholder_id, ContentId cache_content_id, fs::ContentAttributes attr) {
        AMS_UNUSED(out_rights_id, placeholder_id, cache_content_id, attr);
        R_THROW(ncm::ResultNotSupported());
    }

    Result ReadOnlyContentStorageImpl::RegisterPath(const ContentId &content_id, const Path &path) {
        AMS_UNUSED(content_id, path);
        R_THROW(ncm::ResultInvalidOperation());
    }

    Result ReadOnlyContentStorageImpl::ClearRegisteredPath() {
        R_THROW(ncm::ResultInvalidOperation());
    }

    Result ReadOnlyContentStorageImpl::GetProgramId(sf::Out<ncm::ProgramId> out, ContentId content_id, fs::ContentAttributes attr) {
        R_TRY(this->EnsureEnabled());

        /* Get the path of the content. */
        Path path;
        R_TRY(this->GetPath(std::addressof(path), content_id));

        /* Obtain the program id for the content (rutas @Gc pasan por la sesion fsp-srv fresca hacia fs.mitm). */
        ncm::ProgramId program_id{};
        Result pid_rc = ResultSuccess();
        if (std::strncmp(path.str, "@Gc", 3) == 0) {
            pid_rc = fs::GetProgramIdViaFreshFsp(std::addressof(program_id.value), path.str, attr);
        } else {
            pid_rc = fs::GetProgramId(std::addressof(program_id), path.str, attr);
        }
        if (R_FAILED(pid_rc)) {
            char cid_hex[33];
            FormatCidHex(cid_hex, content_id);
            fs::impl::VgcNcmDiagLog("[ncm][GC-CS] GetProgramId(%s, '%s') FAILED rc=0x%X", cid_hex, path.str, pid_rc.GetValue());
            R_RETURN(pid_rc);
        }

        out.SetValue(program_id);
        R_SUCCEED();
    }

}
