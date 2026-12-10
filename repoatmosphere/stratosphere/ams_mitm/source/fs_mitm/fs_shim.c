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
#include "fs_shim.h"

/* Missing fsp-srv commands. */
static Result _fsOpenSession(Service *s, Service* out, u32 cmd_id) {
    return serviceDispatch(s, cmd_id,
        .out_num_objects = 1,
        .out_objects = out,
    );
}

Result fsOpenFileSystemWithPatchFwd(Service* s, FsFileSystem* out, u64 id, FsFileSystemType fsType) {
    const struct {
        u32 fsType;
        u64 id;
    } in = { fsType, id };

    return serviceDispatchIn(s, 7, in,
        .out_num_objects = 1,
        .out_objects = &out->s
    );
}

Result fsOpenFileSystemWithIdObsoleteFwd(Service* s, FsFileSystem* out, const char* contentPath, u64 id, FsFileSystemType fsType) {
    const struct {
        u32 fsType;
        u64 id;
    } in = { fsType, id };

    return serviceDispatchIn(s, 8, in,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
        .buffers = { { contentPath, FS_MAX_PATH } },
        .out_num_objects = 1,
        .out_objects = &out->s
    );
}

Result fsOpenFileSystemWithIdFwd(Service* s, FsFileSystem* out, const char* contentPath, FsContentAttributes attributes, u64 id, FsFileSystemType fsType) {
    const struct {
        u8 attributes;
        u8 pad[3];
        u32 fsType;
        u64 id;
    } in = { attributes, {0}, fsType, id };

    return serviceDispatchIn(s, 10, in,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
        .buffers = { { contentPath, FS_MAX_PATH } },
        .out_num_objects = 1,
        .out_objects = &out->s
    );
}

Result fsOpenBisStorageFwd(Service* s, FsStorage* out, FsBisPartitionId partition_id) {
    const u32 tmp = partition_id;
    return serviceDispatchIn(s, 12, tmp,
        .out_num_objects = 1,
        .out_objects = &out->s,
    );
}

Result fsOpenSdCardFileSystemFwd(Service* s, FsFileSystem* out) {
    return _fsOpenSession(s, &out->s, 18);
}

Result fsOpenSaveDataFileSystemFwd(Service* s, FsFileSystem* out, FsSaveDataSpaceId save_data_space_id, const FsSaveDataAttribute *attr) {
    const struct {
        u8 save_data_space_id;
        u8 pad[7];
        FsSaveDataAttribute attr;
    } in = { (u8)save_data_space_id, {0}, *attr };

    return serviceDispatchIn(s, 51, in,
        .out_num_objects = 1,
        .out_objects = &out->s,
    );
}

Result fsOpenGameCardStorageFwd(Service* s, FsStorage* out, u32 handle, u32 partition) {
    const struct {
        u32 handle;
        u32 partition;
    } in = { handle, partition };

    return serviceDispatchIn(s, 30, in,
        .out_num_objects = 1,
        .out_objects = &out->s,
    );
}

Result fsOpenGameCardFileSystemFwd(Service* s, FsFileSystem* out, u32 handle, u32 partition) {
    const struct {
        u32 handle;
        u32 partition;
    } in = { handle, partition };

    return serviceDispatchIn(s, 31, in,
        .out_num_objects = 1,
        .out_objects = &out->s,
    );
}

Result fsOpenDeviceOperatorFwd(Service* s, FsDeviceOperator* out) {
    return _fsOpenSession(s, &out->s, 400);
}

Result fsOpenGameCardDetectionEventNotifierFwd(Service* s, FsEventNotifier* out) {
    return _fsOpenSession(s, &out->s, 501);
}

Result fsGetRightsIdAndKeyGenerationByPathFwd(Service* s, const char* contentPath, FsContentAttributes attributes, u8* out_key_generation, FsRightsId* out_rights_id) {
    const u8 in_attr = (u8)attributes;
    struct {
        u8 key_generation;
        u8 pad[7];
        FsRightsId rights_id;
    } out = {0};

    Result rc = serviceDispatchInOut(s, 610, in_attr, out,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
        .buffers = { { contentPath, FS_MAX_PATH } },
    );
    if (R_SUCCEEDED(rc)) {
        if (out_key_generation) *out_key_generation = out.key_generation;
        if (out_rights_id) *out_rights_id = out.rights_id;
    }
    return rc;
}

Result fsGetProgramIdFwd(Service* s, u64* out_program_id, const char* contentPath, FsContentAttributes attributes) {
    const u8 in_attr = (u8)attributes;
    u64 pid = 0;

    Result rc = serviceDispatchInOut(s, 618, in_attr, pid,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
        .buffers = { { contentPath, FS_MAX_PATH } },
    );
    if (R_SUCCEEDED(rc) && out_program_id) {
        *out_program_id = pid;
    }
    return rc;
}

Result fsOpenDataStorageByCurrentProcessFwd(Service* s, FsStorage* out) {
    return _fsOpenSession(s, &out->s, 200);
}

Result fsOpenDataStorageByProgramIdFwd(Service* s, FsStorage* out, u64 id) {
    return serviceDispatchIn(s, 201, id,
        .out_num_objects = 1,
        .out_objects = &out->s,
    );
}

Result fsOpenDataStorageByDataIdFwd(Service* s, FsStorage* out, u64 data_id, NcmStorageId storage_id) {
    const struct {
        u8 storage_id;
        u64 data_id;
    } in = { storage_id, data_id };

    return serviceDispatchIn(s, 202, in,
        .out_num_objects = 1,
        .out_objects = &out->s,
    );
}

Result fsOpenDataStorageWithProgramIndexFwd(Service* s, FsStorage* out, u8 program_index) {
    return serviceDispatchIn(s, 205, program_index,
        .out_num_objects = 1,
        .out_objects = &out->s,
    );
}

Result fsOpenDataStorageByPathFwd(Service* s, FsStorage* out, const char* contentPath, FsContentAttributes attributes, FsFileSystemType fsType) {
    const struct {
        u8 attributes;
        u8 pad[3];
        u32 fsType;
    } in = { attributes, {0}, fsType };

    return serviceDispatchIn(s, 206, in,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
        .buffers = { { contentPath, FS_MAX_PATH } },
        .out_num_objects = 1,
        .out_objects = &out->s
    );
}

Result fsOpenDataStorageByCurrentProcessForBatchReadFwd(Service* s, FsStorageForBatchRead* out) {
    return _fsOpenSession(s, &out->s, 210);
}

Result fsOpenDataStorageByProgramIdForBatchReadFwd(Service* s, FsStorageForBatchRead* out, u64 id) {
    return serviceDispatchIn(s, 211, id,
        .out_num_objects = 1,
        .out_objects = &out->s,
    );
}

Result fsOpenDataStorageWithProgramIndexForBatchReadFwd(Service* s, FsStorageForBatchRead* out, u8 program_index) {
    return serviceDispatchIn(s, 212, program_index,
        .out_num_objects = 1,
        .out_objects = &out->s,
    );
}

Result fsOpenDataStorageByPathForBatchReadFwd(Service* s, FsStorageForBatchRead* out, const char* contentPath, FsContentAttributes attributes, FsFileSystemType fsType) {
    const struct {
        u8 attributes;
        u8 pad[3];
        u32 fsType;
    } in = { attributes, {0}, fsType };

    return serviceDispatchIn(s, 213, in,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcPointer | SfBufferAttr_FixedSize },
        .buffers = { { contentPath, FS_MAX_PATH } },
        .out_num_objects = 1,
        .out_objects = &out->s
    );
}

Result fsRegisterProgramIndexMapInfoFwd(Service* s, const void *buf, size_t buf_size, s32 count) {
    return serviceDispatchIn(s, 810, count,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias },
        .buffers = { { buf, buf_size } },
    );
}
