#ifndef ARCHIVE_UTILS_H
#define ARCHIVE_UTILS_H

#include <QString>
#include <QStringList>

namespace archive_utils {

// 把 sources 中的每个文件/目录打进 zipPath。
// 目录会递归遍历；zip 内路径以 source 的父目录为基准。
bool compress(const QStringList &sources, const QString &zipPath);

// 把 zipPath 解压到 destDir（不存在则创建）。
bool extract(const QString &zipPath, const QString &destDir);

// test() 遍历所有条目，分块解压丢弃，miniz 内部校验 CRC。
// 返回 true 表示全部条目完好；false 时若 errorMsg 非空，写入首个失败条目描述。
bool test(const QString &zipPath, QString *errorMsg = nullptr);

} // namespace archive_utils

#endif