/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#define __STDC_LIMIT_MACROS
#include "utils/BaseUtil.h"
#include "utils/ZipUtil.h"

#include "utils/ByteWriter.h"
#include "utils/ScopedWin.h"
#include "utils/WinUtil.h"
#include "utils/DirIter.h"
#include "utils/FileUtil.h"
#include "utils/LzmaSimpleArchive.h"

extern "C" {
#include <unarr.h>
#include <zlib.h>
}

static bool InflateBlock(const u8* src, u32 len, u8* dst, u32 size) {
    z_stream z{};
    z.next_in = (Bytef*)src;
    z.avail_in = len;
    if (inflateInit(&z) != Z_OK) return false;
    z.next_out = dst;
    z.avail_out = size;
    bool ok = inflate(&z, Z_FINISH) == Z_STREAM_END && z.total_out == size && !z.avail_in;
    inflateEnd(&z);
    return ok;
}

// Each worker writes to a disjoint slice of the font. The calling thread
// participates, so a busy or unavailable Windows pool can never block progress.
struct FontBlocks {
    static constexpr int count = 8;
    const u8* streams[count];
    u32 lengths[count];
    bool decoded[count]{};
    LONG next = -1;
    u8* dest;
    u32 size;
    bool dense;
    static void CALLBACK Run(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) {
        auto& job = *static_cast<FontBlocks*>(context);
        for (;;) {
            LONG i = InterlockedIncrement(&job.next);
            if (i >= count) break;
            u32 offset = job.size * i / count;
            u32 bytes = job.size * (i + 1) / count - offset;
            job.decoded[i] = job.dense ?
                lzma::Decompress(job.streams[i], job.lengths[i], job.dest + offset, bytes) :
                InflateBlock(job.streams[i], job.lengths[i], job.dest + offset, bytes);
        }
    }
    bool decode(const u8* src, u32 len) {
        if (len < sizeof(lengths) || size < count) return false;
        memcpy(lengths, src, sizeof(lengths));
        src += sizeof(lengths);
        len -= sizeof(lengths);
        for (int i = 0; i < count; i++) {
            if (!lengths[i] || lengths[i] > len) return false;
            streams[i] = src;
            src += lengths[i];
            len -= lengths[i];
        }
        if (len) return false;
        auto work = CreateThreadpoolWork(Run, this, nullptr);
        if (work) {
            int workers = std::min(count, (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
            for (int i = 1; i < workers; ++i) SubmitThreadpoolWork(work);
        }
        Run(nullptr, this, nullptr);
        if (work) {
            WaitForThreadpoolWorkCallbacks(work, TRUE);
            CloseThreadpoolWork(work);
        }
        for (bool ok : decoded) if (!ok) return false;
        return true;
    }
};

// The regular Visual Studio projects can still embed the original files directly.
ByteSlice UnpackReaderData(const u8* src, int len) {
    if (!src || len <= 0) return {};
    bool dense = len >= 4 && !memcmp(src, "MoL2", 4);
    bool split = dense || (len >= 4 && !memcmp(src, "MoZ2", 4));
    if (!split && (len < 4 || memcmp(src, "MoZ1", 4))) return ByteSlice(src, len).Clone();
    if (len <= 8) return {};
    u32 size;
    memcpy(&size, src + 4, sizeof(size));
    if (!size || size > 64 * 1024 * 1024) return {};
    auto data = (u8*)malloc(size + 1);
    if (!data) return {};
    FontBlocks blocks{};
    blocks.dest = data;
    blocks.size = size;
    blocks.dense = dense;
    bool ok = split ? blocks.decode(src + 8, len - 8) : InflateBlock(src + 8, len - 8, data, size);
    if (!ok) {
        free(data);
        return {};
    }
    data[size] = 0;
    return {data, size};
}

ByteSlice LoadDataResource(int resId) {
    LoadedDataResource res{};
    if (!LockDataResource(resId, &res)) return {};
    return UnpackReaderData(res.data, res.dataSize);
}

/***** ZipCreator *****/

class FileWriteStream : public ISequentialStream {
    HANDLE hFile;
    LONG refCount;

  public:
    explicit FileWriteStream(const char* filePath) : refCount(1) {
        WCHAR* path = ToWStrTemp(filePath);
        hFile =
            CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    virtual ~FileWriteStream() { CloseHandle(hFile); }
    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) {
        static const QITAB qit[] = {QITABENT(FileWriteStream, ISequentialStream), {nullptr}};
        return QISearch(this, qit, riid, ppv);
    }
    IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&refCount); }
    IFACEMETHODIMP_(ULONG) Release() {
        LONG newCount = InterlockedDecrement(&refCount);
        if (newCount == 0) {
            delete this;
        }
        return newCount;
    }
    // ISequentialStream
    IFACEMETHODIMP Read(void*, ULONG, ULONG*) { return E_NOTIMPL; }
    IFACEMETHODIMP Write(const void* data, ULONG size, ULONG* written) {
        bool ok = WriteFile(hFile, data, size, written, nullptr);
        return ok && *written == size ? S_OK : E_FAIL;
    }
};

ZipCreator::ZipCreator(const char* zipFilePath) : bytesWritten(0), fileCount(0) {
    stream = new FileWriteStream(zipFilePath);
}

ZipCreator::ZipCreator(ISequentialStream* stream) : bytesWritten(0), fileCount(0) {
    stream->AddRef();
    this->stream = stream;
}

ZipCreator::~ZipCreator() {
    stream->Release();
}

bool ZipCreator::WriteData(const void* data, size_t size) {
    ULONG written = 0;
    HRESULT res = stream->Write(data, (ULONG)size, &written);
    if (FAILED(res) || written != size) {
        return false;
    }
    bytesWritten += written;
    return true;
}

static u32 zip_compress(void* dst, u32 dstlen, const void* src, u32 srclen) {
    z_stream stream = {nullptr};
    stream.next_in = (Bytef*)src;
    stream.avail_in = srclen;
    stream.next_out = (Bytef*)dst;
    stream.avail_out = dstlen;

    u32 newdstlen = 0;
    int err = deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    if (err != Z_OK) {
        return 0;
    }
    err = deflate(&stream, Z_FINISH);
    if (Z_STREAM_END == err) {
        newdstlen = stream.total_out;
    }
    err = deflateEnd(&stream);
    if (err != Z_OK) {
        return 0;
    }
    return newdstlen;
}

bool ZipCreator::AddFileData(const char* nameUtf8, const void* data, size_t size, u32 dosdate) {
    ReportIf(size >= UINT32_MAX);
    ReportIf(str::Len(nameUtf8) >= UINT16_MAX);
    if (size >= UINT32_MAX) {
        return false;
    }

    size_t fileOffset = bytesWritten;
    u16 flags = (1 << 11); // filename is UTF-8
    uInt crc = crc32(0, (const Bytef*)data, (uInt)size);
    size_t namelen = str::Len(nameUtf8);
    if (namelen >= UINT16_MAX) {
        return false;
    }

    u16 method = Z_DEFLATED;
    uLongf compressedSize = (u32)size;
    char* compressed = AllocArrayTemp<char>(size);
    if (!compressed) {
        return false;
    }
    compressedSize = zip_compress(compressed, (u32)size, data, (u32)size);
    if (!compressedSize) {
        method = 0; // Store
        memcpy(compressed, data, size);
        compressedSize = (u32)size;
    }

    constexpr size_t kHdrSize = 30;
    ByteWriterLE local(kHdrSize);
    local.Write32(0x04034B50); // signature
    local.Write16(20);         // version needed to extract
    local.Write16(flags);
    local.Write16(method);
    local.Write32(dosdate);
    local.Write32(crc);
    local.Write32(compressedSize);
    local.Write32((u32)size);
    local.Write16((u16)namelen);
    local.Write16(0); // extra field length
    ReportIf(local.d.size() != kHdrSize);

    char* localHeader = local.d.Get();
    bool ok = WriteData(localHeader, kHdrSize);
    ok = ok && WriteData(nameUtf8, namelen);
    ok = ok && WriteData(compressed, compressedSize);

    constexpr size_t kCentralSize = 46;
    ByteWriterLE central(kCentralSize);
    central.Write32(0x02014B50); // signature
    central.Write16(20);         // version made by
    central.Write16(20);         // version needed to extract
    central.Write16(flags);
    central.Write16(method);
    central.Write32(dosdate);
    central.Write32(crc);
    central.Write32(compressedSize);
    central.Write32((u32)size);
    central.Write16((u16)namelen);
    central.Write16(0); // extra field length
    central.Write16(0); // file comment length
    central.Write16(0); // disk number
    central.Write16(0); // internal file attributes
    central.Write32(0); // external file attributes
    central.Write32((u32)fileOffset);
    ReportIf(central.d.size() != kCentralSize);

    centraldir.Append(central.d.Get(), kCentralSize);
    centraldir.Append(nameUtf8, namelen);

    fileCount++;
    return ok;
}

// add a given file under (optional) nameInZip
bool ZipCreator::AddFile(const char* path, const char* nameInZip) {
    ByteSlice fileData = file::ReadFile(path);
    if (!fileData) {
        return false;
    }

    u32 dosdatetime = 0;
    FILETIME ft = file::GetModificationTime(path);
    if (ft.dwLowDateTime || ft.dwHighDateTime) {
        FILETIME ftLocal;
        WORD dosDate, dosTime;
        if (FileTimeToLocalFileTime(&ft, &ftLocal) && FileTimeToDosDateTime(&ftLocal, &dosDate, &dosTime)) {
            dosdatetime = MAKELONG(dosTime, dosDate);
        }
    }

    if (!nameInZip) {
        nameInZip = path::IsAbsolute(path) ? path::GetBaseNameTemp(path) : path;
    }

    char* name = str::Dup(nameInZip);
    str::TransCharsInPlace(name, "\\", "/");

    bool res = AddFileData(name, fileData.Get(), fileData.size(), dosdatetime);
    fileData.Free();
    return res;
}

// we use the filePath relative to dir as the zip name
bool ZipCreator::AddFileFromDir(const char* filePath, const char* dir) {
    if (str::IsEmpty(dir) || !str::StartsWith(filePath, dir)) {
        return false;
    }
    const char* nameInZip = filePath + str::Len(dir) + 1;
    if (!path::IsSep(nameInZip[-1])) {
        return false;
    }
    return AddFile(filePath, nameInZip);
}

bool ZipCreator::AddDir(const char* dir, bool recursive) {
    DirIter di{dir};
    di.recurse = recursive;
    bool ok;
    for (DirIterEntry* de : di) {
        ok = this->AddFileFromDir(de->filePath, dir);
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool ZipCreator::Finish() {
    ReportIf(bytesWritten >= UINT32_MAX);
    ReportIf(fileCount >= UINT16_MAX);
    if (bytesWritten >= UINT32_MAX || fileCount >= UINT16_MAX) {
        return false;
    }

    constexpr size_t kDirSize = 22;
    ByteWriterLE eocd(kDirSize);
    eocd.Write32(0x06054B50); // signature
    eocd.Write16(0);          // disk number
    eocd.Write16(0);          // disk number of central directory
    eocd.Write16((u16)fileCount);
    eocd.Write16((u16)fileCount);
    eocd.Write32((u32)centraldir.size());
    eocd.Write32((u32)bytesWritten);
    eocd.Write16(0); // comment len
    ReportIf(eocd.d.size() != kDirSize);

    bool ok = WriteData(centraldir.Get(), centraldir.size());
    ok = ok && WriteData(eocd.d.Get(), kDirSize);
    return ok;
}

IStream* OpenDirAsZipStream(const char* dirPath, bool recursive) {
    if (!dir::Exists(dirPath)) {
        return nullptr;
    }

    ScopedComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) {
        return nullptr;
    }

    ZipCreator zc(stream);
    if (!zc.AddDir(dirPath, recursive)) {
        return nullptr;
    }
    if (!zc.Finish()) {
        return nullptr;
    }

    stream->AddRef();
    return stream;
}

// adapted from https://www.cocoanetics.com/2012/02/decompressing-files-into-memory/
// d is a content of gzip file
// returns uncpmpressed data
// the returned data will have 2 zero bytes at end to make sure it's also
// a 0-terminated char* or WCHA* string
// those 2 bytes are not reported as
ByteSlice Ungzip(const ByteSlice& d) {
    size_t len = d.size();
    u8* dataCompr = d.d;
    // aggressive growth for uncompressed buffer because I use this
    // for .syntex files and they compress really well
    size_t lenUncr = len * 2;

    bool done = false;
    int res;

    z_stream strm;
    strm.next_in = (Bytef*)dataCompr;
    strm.avail_in = (uInt)len;
    strm.total_out = 0;
    strm.zalloc = Z_NULL;
    strm.zfree = Z_NULL;

    res = inflateInit2(&strm, (15 + 32));
    if (res != Z_OK) {
        return {};
    }

    // +2 for space for terminating char* or WCHAR*
    u8* dataUncr = AllocArray<u8>(lenUncr + 2);
    if (!dataUncr) {
        return {};
    }

    while (!done) {
        if (strm.total_out >= lenUncr) {
            size_t newLen = lenUncr * 2;
            u8* dataUncr2 = (u8*)realloc(dataUncr, newLen + 2);
            if (!dataUncr2) {
                free((void*)dataUncr);
                return {};
            }
            dataUncr = dataUncr2;
            lenUncr = newLen;
        }

        strm.next_out = dataUncr + strm.total_out;
        strm.avail_out = (uInt)lenUncr - (uInt)strm.total_out;

        // Inflate another chunk.
        res = inflate(&strm, Z_SYNC_FLUSH);

        if (res == Z_STREAM_END) {
            done = true;
        } else if (res != Z_OK) {
            break;
        }
    }
    res = inflateEnd(&strm);
    if (!done || res != Z_OK) {
        free((void*)dataUncr);
        return {};
    }

    lenUncr = strm.total_out;
    // also make it a valid 0-terminated char* or WCHAR* string
    dataUncr[lenUncr] = 0;
    dataUncr[lenUncr + 1] = 0;
    return {dataUncr, lenUncr};
}
