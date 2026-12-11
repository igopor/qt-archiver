#include "archive_utils.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSet>

#include "miniz.h"

namespace {

inline void logErr(const char *where)
{
    qWarning("archive_utils: %s failed", where);
}

// zip 内部路径统一用 '/'
inline QString toZipName(const QString &p)
{
    QString s = p;
    s.replace('\\', '/');
    return s;
}

// 返回 true 表示 entryName 安全，outFullPath 写入规范化绝对路径。
// 规则：拒绝绝对路径、盘符；cleanPath 归约 '..' 后必须仍落在 destDir 内。
bool safeJoinPath(const QString &destDir, const QString &entryName,
                  QString *outFullPath)
{
    if (entryName.isEmpty()) return false;

    QString name = entryName;
    name.replace('\\', '/');

    if (name.startsWith('/')) return false;
    if (name.size() >= 2 && name.at(1) == ':') return false;

    const QString cleanDest = QDir::cleanPath(QDir(destDir).absolutePath());
    const QString cleanFull = QDir::cleanPath(cleanDest + "/" + name);

    if (cleanFull == cleanDest) return false;

    // 目录前缀必须以分隔符结尾，且不能重复添加。
    // 坑：盘符根目录经 cleanPath 后是 "D:/"，末尾已带 '/'，
    //     若再无条件拼 '/' 会得到 "D://"，导致 startsWith 恒为 false，
    //     表现为"解压到 D:\ 根目录时所有条目都被判为不安全、整体失败"。
    QString dirPrefix = cleanDest;
    if (!dirPrefix.endsWith('/')) dirPrefix += '/';

    if (!cleanFull.startsWith(dirPrefix)) return false;

    *outFullPath = cleanFull;
    return true;
}

// ============================================================
// 文件时间戳
// ============================================================
// miniz 在 Windows 上用 utime()（ANSI 窄接口）还原时间戳，
// 对中文文件名会静默失败 —— 表现为"解压出来的文件时间变成了当前时间"。
// 这里用 Qt 的 API（内部走 Unicode 接口）补设，跨编码都可靠。
//
// 注意：QFile::setFileTime 需要一个可写句柄，ReadOnly 打开会失败；
//      ReadWrite 即可，不必真的改动文件内容。
bool applyModTime(const QString &filePath, qint64 unixSeconds)
{
    if (unixSeconds <= 0) return false;

    QFile f(filePath);
    if (!f.open(QIODevice::ReadWrite)) return false;

    const QDateTime dt = QDateTime::fromSecsSinceEpoch(unixSeconds);
    const bool ok = f.setFileTime(dt, QFileDevice::FileModificationTime);
    f.close();
    return ok;
}

// 压缩侧：把源文件的 mtime 传给 miniz。
// miniz 内部会把 time_t 转成 DOS 时间写入包内，
// DOS 时间只有 2 秒精度（tm_sec >> 1），因此包内时间会比原值差 0~1 秒 —— 这是格式限制，非缺陷。
// 另注：DOS 时间以 1980 年为下限，早于 1980 的时间戳无法表示。
bool sourceModTime(const QFileInfo &fi, MZ_TIME_T *out)
{
    if (!fi.exists()) return false;
    const qint64 secs = fi.lastModified().toSecsSinceEpoch();
    if (secs <= 0) return false;
    *out = static_cast<MZ_TIME_T>(secs);
    return true;
}

} // namespace

// ============================================================
// compress
// ============================================================
bool archive_utils::compress(const QStringList &sources, const QString &zipPath)
{
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));

    // miniz 在 Windows 上走 mz_fopen -> MultiByteToWideChar(CP_UTF8)，
    // 即【它要求路径字节是 UTF-8】。因此这里必须用 toUtf8()，
    // 不能用 QFile::encodeName()（那是本地 ANSI 编码，中文 Windows 上是 GBK，会打不开文件）。
    const QByteArray zipPathUtf8 = zipPath.toUtf8();
    if (!mz_zip_writer_init_file(&zip, zipPathUtf8.constData(), 0)) {
        logErr("writer_init_file");
        return false;
    }

    bool ok = true;
    QSet<QString> added;

    auto addFile = [&](const QString &nameInZip, const QByteArray &data,
                       const QFileInfo &srcInfo) -> bool {
        const QString name = toZipName(nameInZip);
        if (added.contains(name)) return true;
        const QByteArray nameUtf8 = name.toUtf8();

        // add_mem 不接受时间参数（写入的是 time(NULL) 即当前时间），
        // 必须用 add_mem_ex_v2 才能把源文件的 mtime 写进包内。
        MZ_TIME_T mtime = 0;
        const bool hasTime = sourceModTime(srcInfo, &mtime);

        if (!mz_zip_writer_add_mem_ex_v2(&zip, nameUtf8.constData(),
                                         data.constData(),
                                         static_cast<size_t>(data.size()),
                                         nullptr, 0, MZ_DEFAULT_COMPRESSION,
                                         0, 0, hasTime ? &mtime : nullptr,
                                         nullptr, 0, nullptr, 0)) {
            logErr("writer_add_mem_ex_v2(file)");
            return false;
        }
        added.insert(name);
        return true;
    };

    auto addEmptyDir = [&](const QString &nameInZip) -> bool {
        QString name = toZipName(nameInZip);
        if (!name.endsWith('/')) name += '/';
        if (added.contains(name)) return true;
        const QByteArray nameUtf8 = name.toUtf8();
        if (!mz_zip_writer_add_mem(&zip, nameUtf8.constData(),
                                   nullptr, 0, MZ_NO_COMPRESSION)) {
            logErr("writer_add_mem(dir)");
            return false;
        }
        added.insert(name);
        return true;
    };

    for (const QString &src : sources) {
        QFileInfo fi(src);
        if (!fi.exists()) continue;

        if (fi.isFile()) {
            QFile f(fi.absoluteFilePath());
            if (!f.open(QIODevice::ReadOnly)) { ok = false; break; }
            const QByteArray data = f.readAll();
            f.close();
            if (!addFile(fi.fileName(), data, fi)) { ok = false; break; }
        }
        else if (fi.isDir()) {
            // zip 内路径 = 相对【source 的父目录】
            const QString parentDir = fi.absolutePath();
            const QDir parentQDir(parentDir);

            // ① source 目录自身条目（顶层空目录也能在 7-Zip 看到）
            if (!addEmptyDir(fi.fileName())) { ok = false; break; }

            // ② 递归内部条目
            QDirIterator it(fi.absoluteFilePath(),
                            QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                            QDirIterator::Subdirectories);
            while (it.hasNext()) {
                it.next();
                const QFileInfo entryInfo = it.fileInfo();
                const QString relPath =
                    parentQDir.relativeFilePath(entryInfo.absoluteFilePath());

                if (entryInfo.isDir()) {
                    if (!addEmptyDir(relPath)) { ok = false; break; }
                } else {
                    QFile f(entryInfo.absoluteFilePath());
                    if (!f.open(QIODevice::ReadOnly)) { ok = false; break; }
                    const QByteArray data = f.readAll();
                    f.close();
                    if (!addFile(relPath, data, entryInfo)) { ok = false; break; }
                }
            }
            if (!ok) break;
        }
    }

    if (ok) {
        if (!mz_zip_writer_finalize_archive(&zip)) {
            logErr("writer_finalize");
            ok = false;
        }
    }
    mz_zip_writer_end(&zip);
    return ok;
}

// ============================================================
// extract（带 zip slip 检查）
// ============================================================
bool archive_utils::extract(const QString &zipPath, const QString &destDir)
{
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));

    const QByteArray zipPathUtf8 = zipPath.toUtf8();
    if (!mz_zip_reader_init_file(&zip, zipPathUtf8.constData(), 0)) {
        logErr("reader_init_file");
        return false;
    }

    QDir().mkpath(destDir);

    bool ok = true;
    bool unsafeSkipped = false;
    const mz_uint n = mz_zip_reader_get_num_files(&zip);

    for (mz_uint i = 0; i < n; ++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) {
            logErr("reader_file_stat");
            ok = false; break;
        }

        const QString entryName = QString::fromUtf8(stat.m_filename);
        if (entryName.isEmpty()) continue;

        QString outPath;
        if (!safeJoinPath(destDir, entryName, &outPath)) {
            unsafeSkipped = true;
            qWarning("archive_utils: skip unsafe entry: %s",
                     qPrintable(entryName));
            continue;
        }

        if (entryName.endsWith('/')) {
            if (!QDir().mkpath(outPath)) { ok = false; break; }
        } else {
            const QFileInfo outInfo(outPath);
            if (!QDir().mkpath(outInfo.absolutePath())) { ok = false; break; }

            // 目标路径同样必须是 UTF-8 字节，否则 miniz 会写出乱码文件名
            const QByteArray outUtf8 = outPath.toUtf8();
            if (!mz_zip_reader_extract_to_file(&zip, i, outUtf8.constData(), 0)) {
                logErr("reader_extract_to_file");
                ok = false; break;
            }

            // miniz 内部的 utime() 是 ANSI 窄接口，对中文文件名会静默失败，
            // 导致解压出来的文件时间变成"当前时间"。这里用 Qt API 补设。
            // stat.m_time 是 Unix 秒（miniz 已从 DOS 格式还原）。
            if (!applyModTime(outPath, static_cast<qint64>(stat.m_time))) {
                qWarning("archive_utils: cannot restore mtime for %s",
                         qPrintable(entryName));
            }
        }
    }

    mz_zip_reader_end(&zip);
    // 有 zip slip 条目 → 视为失败，让 UI 明确警告
    return ok && !unsafeSkipped;
}

// ============================================================
// test（iter 分块 + iter_free 判 CRC）
// ============================================================
bool archive_utils::test(const QString &zipPath, QString *errorMsg)
{
    if (errorMsg) errorMsg->clear();

    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));

    const QByteArray zipPathUtf8 = zipPath.toUtf8();
    if (!mz_zip_reader_init_file(&zip, zipPathUtf8.constData(), 0)) {
        if (errorMsg) *errorMsg = QObject::tr("无法打开压缩包");
        return false;
    }

    bool ok = true;
    char buf[64 * 1024];
    const mz_uint n = mz_zip_reader_get_num_files(&zip);

    for (mz_uint i = 0; i < n; ++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) {
            if (errorMsg)
                *errorMsg = QObject::tr("读取条目信息失败（索引 %1）").arg(i);
            ok = false; break;
        }

        // 目录条目 / 空文件无数据可校验
        if (stat.m_is_directory || stat.m_uncomp_size == 0) continue;

        mz_zip_reader_extract_iter_state *iter =
            mz_zip_reader_extract_iter_new(&zip, i, 0);
        if (!iter) {
            if (errorMsg)
                *errorMsg = QObject::tr("无法开始解压条目：%1")
                                .arg(QString::fromUtf8(stat.m_filename));
            ok = false; break;
        }

        // read 返回 0 既可能 EOF 也可能出错，不能用来判成功；
        // 必须用 iter_free 的返回值判 CRC。
        while (mz_zip_reader_extract_iter_read(iter, buf, sizeof(buf)) > 0) {
            // discard
        }

        if (!mz_zip_reader_extract_iter_free(iter)) {
            if (errorMsg)
                *errorMsg = QObject::tr("条目 CRC 校验失败：%1")
                                .arg(QString::fromUtf8(stat.m_filename));
            ok = false; break;
        }
    }

    mz_zip_reader_end(&zip);
    return ok;
}