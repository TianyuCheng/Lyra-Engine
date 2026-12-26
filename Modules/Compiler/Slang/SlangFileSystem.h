#pragma once

#ifndef LYRA_MODULE_COMPILER_SLANG_FILESYSTEM_H
#define LYRA_MODULE_COMPILER_SLANG_FILESYSTEM_H

#include <atomic>
#include "SlangCommon.h"
#include <Lyra/FileSystem/VFSPath.h>
#include <Lyra/FileSystem/VFSTypes.h>

using namespace lyra;

struct SlangBlobImpl : public ISlangBlob
{
public:
    explicit SlangBlobImpl(Vector<char> data);
    explicit SlangBlobImpl(const void* data, size_t size);
    explicit SlangBlobImpl(StringView text);

    auto getInterface(const SlangUUID& uuid) -> ISlangUnknown*;

    SLANG_IUNKNOWN_ALL

    SLANG_NO_THROW auto SLANG_MCALL getBufferPointer() -> const void* override;
    SLANG_NO_THROW auto SLANG_MCALL getBufferSize() -> size_t override;

private:
    std::atomic<uint> m_refCount{0};
    Vector<char>      data_;
};

auto make_blob(const void* data, size_t size) -> ComPtr<ISlangBlob>;
auto make_blob(StringView text) -> ComPtr<ISlangBlob>;
auto make_blob(Vector<char> data) -> ComPtr<ISlangBlob>;

struct SlangVFSFileSystem : public ISlangFileSystemExt
{
public:
    explicit SlangVFSFileSystem(FileLoader* loader, const Vector<String>& search_dirs, CompileTarget target = CompileTarget::SPIRV);

    auto getInterface(const SlangUUID& uuid) -> ISlangUnknown*;

    SLANG_IUNKNOWN_ALL

    SLANG_NO_THROW auto SLANG_MCALL castAs(const SlangUUID& guid) -> void* override;

    SLANG_NO_THROW auto SLANG_MCALL loadFile(const char* path, ISlangBlob** outBlob) -> SlangResult override;

    SLANG_NO_THROW auto SLANG_MCALL calcCombinedPath(
        SlangPathType fromPathType,
        const char*   fromPath,
        const char*   path,
        ISlangBlob**  pathOut) -> SlangResult override;

    SLANG_NO_THROW auto SLANG_MCALL getFileUniqueIdentity(
        const char*  path,
        ISlangBlob** outUniqueIdentity) -> SlangResult override;

    SLANG_NO_THROW auto SLANG_MCALL getPathType(
        const char*    path,
        SlangPathType* pathTypeOut) -> SlangResult override;

    SLANG_NO_THROW auto SLANG_MCALL getPath(
        ::PathKind   kind,
        const char*  path,
        ISlangBlob** outPath) -> SlangResult override;

    SLANG_NO_THROW auto SLANG_MCALL clearCache() -> void override;

    SLANG_NO_THROW auto SLANG_MCALL enumeratePathContents(
        const char*                path,
        FileSystemContentsCallBack callback,
        void*                      userData) -> SlangResult override;

    SLANG_NO_THROW auto SLANG_MCALL getOSPathKind() -> ::OSPathKind override;

private:
    std::atomic<uint> m_refCount{0};
    FileLoader*       loader_ = nullptr;
    Vector<String>    search_dirs_;
    CompileTarget     target_ = CompileTarget::SPIRV;
};

#endif // LYRA_MODULE_COMPILER_SLANG_FILESYSTEM_H
