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
#include <stratosphere/fssrv/fssrv_interface_adapters.hpp>
#include "fssrv_retry_utility.hpp"

namespace ams::fssrv::impl {

    Result StorageInterfaceAdapter::Read(s64 offset, const ams::sf::OutNonSecureBuffer &buffer, s64 size) {
        /* Check pre-conditions. */
        R_UNLESS(0 <= offset,                                fs::ResultInvalidOffset());
        R_UNLESS(0 <= size,                                  fs::ResultInvalidSize());
        R_UNLESS(size <= static_cast<s64>(buffer.GetSize()), fs::ResultInvalidSize());

        R_RETURN(RetryFinitelyForDataCorrupted([&] () ALWAYS_INLINE_LAMBDA {
            R_RETURN(m_base_storage->Read(offset, buffer.GetPointer(), size));
        }));
    }

    Result StorageInterfaceAdapter::Write(s64 offset, const ams::sf::InNonSecureBuffer &buffer, s64 size) {
        /* Check pre-conditions. */
        R_UNLESS(0 <= offset,                                fs::ResultInvalidOffset());
        R_UNLESS(0 <= size,                                  fs::ResultInvalidSize());
        R_UNLESS(size <= static_cast<s64>(buffer.GetSize()), fs::ResultInvalidSize());

        /* Temporarily increase our thread's priority. */
        fssystem::ScopedThreadPriorityChangerByAccessPriority cp(fssystem::ScopedThreadPriorityChangerByAccessPriority::AccessMode::Write);

        R_RETURN(m_base_storage->Write(offset, buffer.GetPointer(), size));
    }

    Result StorageInterfaceAdapter::Flush() {
        R_RETURN(m_base_storage->Flush());
    }

    Result StorageInterfaceAdapter::SetSize(s64 size) {
        R_UNLESS(size >= 0, fs::ResultInvalidSize());
        R_RETURN(m_base_storage->SetSize(size));
    }

    Result StorageInterfaceAdapter::GetSize(ams::sf::Out<s64> out) {
        R_RETURN(m_base_storage->GetSize(out.GetPointer()));
    }

    Result StorageInterfaceAdapter::OperateRange(ams::sf::Out<fs::StorageQueryRangeInfo> out, s32 op_id, s64 offset, s64 size) {
        /* N includes this redundant check, so we will too. */
        R_UNLESS(out.GetPointer() != nullptr, fs::ResultNullptrArgument());

        /* Clear the range info. */
        out->Clear();

        if (op_id == static_cast<s32>(fs::OperationId::QueryRange)) {
            fs::FileQueryRangeInfo info;
            R_TRY(m_base_storage->OperateRange(std::addressof(info), sizeof(info), fs::OperationId::QueryRange, offset, size, nullptr, 0));
            out->Merge(info);
        } else if (op_id == static_cast<s32>(fs::OperationId::Invalidate)) {
            R_TRY(m_base_storage->OperateRange(nullptr, 0, fs::OperationId::Invalidate, offset, size, nullptr, 0));
        }

        R_SUCCEED();
    }
    
    Result StorageInterfaceAdapterForBatchRead::BatchRead(const ams::sf::OutNonSecureBuffer &out0, const ams::sf::OutNonSecureBuffer &out1, const ams::sf::OutNonSecureBuffer &out2, const ams::sf::OutNonSecureBuffer &out3, const ams::sf::OutNonSecureBuffer &out4, const ams::sf::OutNonSecureBuffer &out5, const ams::sf::OutNonSecureBuffer &out6, const ams::sf::InBuffer &in)  {
        /* HOS 23.0.0+: hasta 7 buffers de salida (out0..out6).
         * Soporta layout de offsets de 8 B (s64[N] / s64[7]) y layout de pares de 16 B ({s64 offset, s64 size}[N]).
         * Ante cualquier tamano inesperado, devolver ResultUnsupportedOperation() para fallback limpio a Read(). */
        constexpr size_t MaxBatchBuffers = 7;
        const ams::sf::OutNonSecureBuffer * const outs[MaxBatchBuffers] = {
            std::addressof(out0), std::addressof(out1), std::addressof(out2),
            std::addressof(out3), std::addressof(out4), std::addressof(out5),
            std::addressof(out6),
        };

        size_t active_slots = 0;
        for (size_t i = 0; i < MaxBatchBuffers; i++) {
            if (outs[i]->GetSize() > 0) {
                active_slots = i + 1;
            }
        }
        if (active_slots == 0 || in.GetSize() == 0) {
            R_SUCCEED();
        }

        const u8 *in_ptr = static_cast<const u8 *>(static_cast<const void *>(in.GetPointer()));
        R_UNLESS(in_ptr != nullptr, fs::ResultNullptrArgument());

        const size_t in_sz = in.GetSize();
        if (in_sz == active_slots * sizeof(s64) || in_sz == MaxBatchBuffers * sizeof(s64)) {
            const size_t count = in_sz / sizeof(s64);
            for (size_t i = 0; i < count; i++) {
                const size_t sz = outs[i]->GetSize();
                if (sz == 0) continue;
                s64 offset = 0;
                std::memcpy(std::addressof(offset), in_ptr + i * sizeof(s64), sizeof(s64));
                R_UNLESS(offset >= 0, fs::ResultInvalidOffset());
                R_TRY(this->Read(offset, *outs[i], static_cast<s64>(sz)));
            }
            R_SUCCEED();
        }

        constexpr size_t PairEntrySize = sizeof(s64) * 2;
        if (in_sz == active_slots * PairEntrySize || in_sz == MaxBatchBuffers * PairEntrySize) {
            const size_t count = in_sz / PairEntrySize;
            for (size_t i = 0; i < count; i++) {
                const size_t buf_sz = outs[i]->GetSize();
                if (buf_sz == 0) continue;
                s64 offset = 0;
                s64 req_sz = 0;
                std::memcpy(std::addressof(offset), in_ptr + i * PairEntrySize, sizeof(s64));
                std::memcpy(std::addressof(req_sz), in_ptr + i * PairEntrySize + sizeof(s64), sizeof(s64));
                R_UNLESS(offset >= 0 && req_sz >= 0 && static_cast<size_t>(req_sz) <= buf_sz, fs::ResultInvalidSize());
                if (req_sz > 0) {
                    R_TRY(this->Read(offset, *outs[i], req_sz));
                }
            }
            R_SUCCEED();
        }

        R_THROW(fs::ResultUnsupportedOperation());
    }

}
