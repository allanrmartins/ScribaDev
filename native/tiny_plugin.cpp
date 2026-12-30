#include "tiny_plugin.hpp"
#ifdef Q_OS_WIN
#include <windows.h>
#include <bcrypt.h>
#else
#include <CommonCrypto/CommonDigest.h>
#include <sys/stat.h>
#endif
#include <limits>

namespace scriba::pure::tiny {
QByteArray sha256(QByteArrayView data) {
    if (data.size()>std::numeric_limits<unsigned int>::max())
        throw std::runtime_error("Componente TinyASR excede o limite de tamanho.");
    QByteArray digest(32,Qt::Uninitialized);
#ifdef Q_OS_WIN
    // The SHA-256 pseudo-handle is available on all supported Windows versions.
    auto input=reinterpret_cast<PUCHAR>(const_cast<char*>(data.data()));
    if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,input,
                static_cast<ULONG>(data.size()),reinterpret_cast<PUCHAR>(digest.data()),32)))
#else
    if (!CC_SHA256(data.data(),static_cast<CC_LONG>(data.size()),
                   reinterpret_cast<unsigned char*>(digest.data())))
#endif
        throw std::runtime_error("Falha na verificação SHA-256 do TinyASR.");
    return digest.toHex();
}

// Metadata is used only to invalidate a resident, already verified model.
// A new decoder model or explicit --check always verifies the actual bytes.
static bool identity(const QString& path,Identity& id) {
#ifdef Q_OS_WIN
    HANDLE h=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (h==INVALID_HANDLE_VALUE) return false;
    FILE_BASIC_INFO basic{};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok=GetFileInformationByHandle(h,&info) &&
        GetFileInformationByHandleEx(h,FileBasicInfo,&basic,sizeof basic);
    CloseHandle(h);
    if (!ok || (info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)))
        return false;
    id={info.dwVolumeSerialNumber,(quint64(info.nFileIndexHigh)<<32)|info.nFileIndexLow,
        quint64(basic.LastWriteTime.QuadPart),quint64(basic.ChangeTime.QuadPart)};
#else
    struct stat info{};
    if (lstat(QFile::encodeName(path).constData(),&info)!=0 || !S_ISREG(info.st_mode))
        return false;
    const auto nanos=[](timespec t){return quint64(t.tv_sec)*1000000000ULL+t.tv_nsec;};
    id={quint64(info.st_dev),quint64(info.st_ino),nanos(info.st_mtimespec),nanos(info.st_ctimespec)};
#endif
    return true;
}

bool snapshot(const QString& dir,Snapshot& ids) {
    if (QFileInfo(dir).isSymLink()) return false;
    for (size_t i=0;i<assets.size();++i) {
        const QFileInfo file(QDir(dir),QString::fromLatin1(assets[i].name));
        if (file.size()!=assets[i].size || !identity(file.absoluteFilePath(),ids[i])) return false;
    }
    return true;
}

static QByteArray verifiedBytes(const QString& dir,const Asset& asset) {
    const QFileInfo info(QDir(dir),QString::fromLatin1(asset.name));
    QFile file(info.absoluteFilePath());
    if (!info.isSymLink() && info.isFile() && info.size()==asset.size && file.open(QIODevice::ReadOnly)) {
        auto bytes=file.read(asset.size+1);
        if (bytes.size()==asset.size && sha256(bytes)==asset.sha) return bytes;
    }
    return {};
}

QString installed(const QString& profile,bool verify) {
    const auto dir=folder(profile);
    Snapshot before,after;
    if (!snapshot(dir,before)) return {};
    if (verify) {
        for (const auto& asset:assets)
            if (verifiedBytes(dir,asset).isEmpty()) return {};
        if (!snapshot(dir,after) || before!=after) return {};
    }
    return modelFile(dir);
}

VerifiedPackage verifyPackage(const QString& path,bool automatic) {
    VerifiedPackage result;
    const auto dir=QFileInfo(path).absolutePath();
    if (QFileInfo(path).absoluteFilePath()!=modelFile(dir) || !snapshot(dir,result.ids))
        throw std::runtime_error("Pacote TinyASR inválido ou incompleto.");
    result.library=QDir(dir).filePath(assets[0].name);
#ifdef Q_OS_WIN
    // Hold the executable file read-only through verification and LoadLibrary.
    HANDLE pin=CreateFileW(reinterpret_cast<LPCWSTR>(result.library.utf16()),GENERIC_READ,
        FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (pin==INVALID_HANDLE_VALUE) throw std::runtime_error("Biblioteca TinyASR indisponível.");
    result.libraryLock=std::shared_ptr<void>(pin,CloseHandle);
#endif
    // Check executable code last, immediately before the final identity check.
    for (size_t i=assets.size();i-- > 0;) {
        const auto& asset=assets[i];
        auto bytes=verifiedBytes(dir,asset);
        if (bytes.isEmpty())
            throw std::runtime_error(std::string("Arquivo TinyASR ausente ou alterado: ")+asset.name+
                ". Reinstale com scribadev components --model tinyasr.");
        // The in-memory API consumes exactly the bytes that passed SHA-256.
        if (i==1) result.asr=std::move(bytes);
        if (i==2) result.vad=std::move(bytes);
        if (i==3 && automatic) result.lid=std::move(bytes);
    }
    Snapshot after;
    if (!snapshot(dir,after) || result.ids!=after)
        throw std::runtime_error("O pacote TinyASR mudou durante a verificação.");
    return result;
}
} // namespace scriba::pure::tiny
