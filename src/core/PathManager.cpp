#include "PathManager.h"

#include "AppConfig.h"
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QUrl>

namespace
{
const QString kManagedCacheSubdir = QStringLiteral("DataSafeboxCache");
const QString kCacheSentinelFile = QStringLiteral(".datasafebox_cache_dir");

QString normalizeForCompare(const QString &path)
{
    QString cleaned = QDir::cleanPath(path.trimmed());
    while (cleaned.size() > 1 && cleaned.endsWith(QLatin1Char('/')))
    {
#ifdef Q_OS_WIN
        if (cleaned.size() == 3 && cleaned.at(1) == QLatin1Char(':'))
        {
            break;
        }
#endif
        cleaned.chop(1);
    }
    return cleaned;
}

bool pathsEqual(const QString &a, const QString &b)
{
    const QString na = normalizeForCompare(a);
    const QString nb = normalizeForCompare(b);
    if (na.isEmpty() || nb.isEmpty())
    {
        return false;
    }
#ifdef Q_OS_WIN
    return na.compare(nb, Qt::CaseInsensitive) == 0;
#else
    return na == nb;
#endif
}

bool pathIsEqualOrChild(const QString &candidate, const QString &root)
{
    const QString nc = normalizeForCompare(candidate);
    const QString nr = normalizeForCompare(root);
    if (nc.isEmpty() || nr.isEmpty())
    {
        return false;
    }
    if (pathsEqual(nc, nr))
    {
        return true;
    }
    const QString prefix = nr.endsWith(QLatin1Char('/')) ? nr : (nr + QLatin1Char('/'));
#ifdef Q_OS_WIN
    return nc.startsWith(prefix, Qt::CaseInsensitive);
#else
    return nc.startsWith(prefix);
#endif
}

bool isSystemProtectedPath(const QString &dirPath)
{
    const QString cleaned = normalizeForCompare(dirPath);
    if (cleaned.isEmpty())
    {
        return true;
    }
#ifdef Q_OS_WIN
    static const QStringList kProtectedPrefixes = {QStringLiteral("C:/Windows"), QStringLiteral("C:/Program Files"),
                                                   QStringLiteral("C:/Program Files (x86)"),
                                                   QStringLiteral("C:/ProgramData")};
    for (const QString &prefix : kProtectedPrefixes)
    {
        if (pathIsEqualOrChild(cleaned, prefix))
        {
            return true;
        }
    }
#else
    static const QStringList kProtectedPrefixes = {
        QStringLiteral("/bin"),         QStringLiteral("/sbin"),   QStringLiteral("/usr"),
        QStringLiteral("/etc"),         QStringLiteral("/lib"),    QStringLiteral("/lib64"),
        QStringLiteral("/opt"),         QStringLiteral("/proc"),   QStringLiteral("/sys"),
        QStringLiteral("/dev"),         QStringLiteral("/run"),    QStringLiteral("/boot"),
        QStringLiteral("/root"),        QStringLiteral("/System"), QStringLiteral("/Library"),
        QStringLiteral("/Applications")};
    for (const QString &prefix : kProtectedPrefixes)
    {
        if (pathIsEqualOrChild(cleaned, prefix))
        {
            return true;
        }
    }
#endif
    return false;
}

bool removeDirectoryTreeSafely(const QString &dirPath)
{
    const QFileInfo dirInfo(dirPath);
    if (dirInfo.isSymLink())
    {
        return QFile::remove(dirPath);
    }
    QDir dir(dirPath);
    if (!dir.exists())
    {
        return true;
    }

    bool ok = true;
    const QFileInfoList entries =
        dir.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
    for (const QFileInfo &entry : entries)
    {
        const QString entryPath = entry.absoluteFilePath();
        if (entry.isSymLink())
        {
            ok = QFile::remove(entryPath) && ok;
        }
        else if (entry.isDir())
        {
            ok = removeDirectoryTreeSafely(entryPath) && ok;
        }
        else
        {
            ok = QFile::remove(entryPath) && ok;
        }
    }
    return QDir().rmdir(dirPath) && ok;
}
} // namespace

PathManager::PathManager(QObject *parent) : QObject(parent), m_cacheSizeBytes(0)
{
    m_rootDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (m_rootDir.isEmpty())
    {
        m_rootDir = QCoreApplication::applicationDirPath();
    }
    m_rootDir = QDir(m_rootDir).filePath(AppCfg::environmentDirName());

    m_dataDir = QDir(m_rootDir).filePath("data");
    m_defaultCacheDir = QDir(m_rootDir).filePath("cache");
    m_cacheDir = m_defaultCacheDir;

    ensureDir(m_dataDir);
    ensureDir(m_defaultCacheDir);
    writeCacheSentinel(m_defaultCacheDir);

    // Use settings file in rootDir to avoid creating files in AppData\Roaming
    QSettings settings(QDir(m_rootDir).filePath("settings.ini"), QSettings::IniFormat);
    const QString configuredCacheDir = settings.value("paths/cacheDir").toString().trimmed();
    const QFileInfo configuredInfo(configuredCacheDir);
    if (!configuredCacheDir.isEmpty() && !configuredInfo.isSymLink() && !isForbiddenCacheTarget(configuredCacheDir) &&
        ensureDir(configuredCacheDir))
    {
        m_cacheDir = QDir::cleanPath(configuredCacheDir);
    }
    else
    {
        m_cacheDir = QDir::cleanPath(m_defaultCacheDir);
        if (!configuredCacheDir.isEmpty())
        {
            settings.remove("paths/cacheDir");
        }
    }

    m_defaultTempDir = QDir(m_cacheDir).filePath("temp");
    m_tempDir = m_defaultTempDir;
    ensureDir(m_cacheDir);
    ensureDir(m_defaultTempDir);

    // Remove deprecated temp override to keep cache-root governance.
    settings.remove("paths/tempDir");

    refreshCacheSize();
}

QString PathManager::rootDir() const
{
    return m_rootDir;
}

QString PathManager::dataDir() const
{
    return m_dataDir;
}

QString PathManager::cacheDir() const
{
    return m_cacheDir;
}

QString PathManager::defaultTempDir() const
{
    return m_defaultTempDir;
}

QString PathManager::tempDir() const
{
    return m_tempDir;
}

qint64 PathManager::cacheSizeBytes() const
{
    return m_cacheSizeBytes;
}

QString PathManager::featureDataDir(const QString &feature) const
{
    const QString cleanedFeature = feature.trimmed();
    if (cleanedFeature.isEmpty())
    {
        return m_dataDir;
    }
    const QString dirPath = QDir(m_dataDir).filePath(cleanedFeature);
    ensureDir(dirPath);
    return QDir::cleanPath(dirPath);
}

QString PathManager::featureCacheDir(const QString &feature) const
{
    const QString cleanedFeature = feature.trimmed();
    if (cleanedFeature.isEmpty())
    {
        return m_cacheDir;
    }
    const QString dirPath = QDir(m_cacheDir).filePath(cleanedFeature);
    ensureDir(dirPath);
    return QDir::cleanPath(dirPath);
}

QString PathManager::featureTempDir(const QString &feature) const
{
    const QString cleanedFeature = feature.trimmed();
    if (cleanedFeature.isEmpty())
    {
        return m_tempDir;
    }
    const QString dirPath = QDir(m_tempDir).filePath(cleanedFeature);
    ensureDir(dirPath);
    return QDir::cleanPath(dirPath);
}

bool PathManager::setTempDir(const QString &dirPath)
{
    const QString trimmed = dirPath.trimmed();
    if (trimmed.isEmpty())
    {
        return false;
    }

    const QFileInfo baseInfo(trimmed);
    if (baseInfo.isSymLink())
    {
        return false;
    }

    const QString cleanedBase = QDir::cleanPath(trimmed);
    if (isSystemProtectedPath(cleanedBase) || pathIsEqualOrChild(cleanedBase, QCoreApplication::applicationDirPath()) ||
        pathIsEqualOrChild(cleanedBase, m_dataDir))
    {
        return false;
    }

    // Always place custom cache data inside a dedicated managed subfolder so clearing
    // cache can never wipe arbitrary user files in a broad directory (e.g. Desktop/Documents).
    QString managedPath = cleanedBase;
    if (!pathsEqual(cleanedBase, m_defaultCacheDir) &&
        QFileInfo(cleanedBase).fileName().compare(kManagedCacheSubdir, Qt::CaseInsensitive) != 0)
    {
        managedPath = QDir::cleanPath(QDir(cleanedBase).filePath(kManagedCacheSubdir));
    }

    if (isForbiddenCacheTarget(managedPath) || QFileInfo(managedPath).isSymLink())
    {
        return false;
    }

    if (!ensureDir(managedPath) || !writeCacheSentinel(managedPath))
    {
        return false;
    }

    const QString normalized = QDir::cleanPath(managedPath);

    if (pathsEqual(normalized, m_cacheDir))
    {
        return true;
    }

    m_cacheDir = normalized;
    m_defaultTempDir = QDir(m_cacheDir).filePath("temp");
    m_tempDir = m_defaultTempDir;
    ensureDir(m_defaultTempDir);

    // Use settings file in rootDir to avoid creating files in AppData\Roaming
    QSettings settings(QDir(m_rootDir).filePath("settings.ini"), QSettings::IniFormat);
    settings.setValue("paths/cacheDir", m_cacheDir);
    settings.remove("paths/tempDir");
    emit cacheDirChanged();
    emit tempDirChanged();
    refreshCacheSize();
    return true;
}

void PathManager::resetTempDir()
{
    const QString normalizedDefault = QDir::cleanPath(m_defaultCacheDir);
    if (QDir::cleanPath(m_cacheDir) == normalizedDefault)
    {
        return;
    }

    m_cacheDir = normalizedDefault;
    m_defaultTempDir = QDir(m_cacheDir).filePath("temp");
    m_tempDir = m_defaultTempDir;
    ensureDir(m_cacheDir);
    ensureDir(m_defaultTempDir);

    // Use settings file in rootDir to avoid creating files in AppData\Roaming
    QSettings settings(QDir(m_rootDir).filePath("settings.ini"), QSettings::IniFormat);
    settings.remove("paths/cacheDir");
    settings.remove("paths/tempDir");
    emit cacheDirChanged();
    emit tempDirChanged();
    refreshCacheSize();
}

bool PathManager::openTempDir()
{
    return openPath(m_cacheDir);
}

bool PathManager::openPath(const QString &path)
{
    const QString cleaned = QDir::cleanPath(path);
    if (!ensureDir(cleaned))
    {
        return false;
    }
    return QDesktopServices::openUrl(QUrl::fromLocalFile(cleaned));
}

qint64 PathManager::refreshCacheSize()
{
    const qint64 currentSize = calculateDirSize(m_cacheDir);
    if (currentSize != m_cacheSizeBytes)
    {
        m_cacheSizeBytes = currentSize;
        emit cacheSizeChanged();
    }
    return m_cacheSizeBytes;
}

qint64 PathManager::clearCache()
{
    if (!isSafeToClearCacheDir(m_cacheDir))
    {
        return 0;
    }

    const qint64 before = refreshCacheSize();

    clearDirContents(m_cacheDir, true);

    const qint64 after = refreshCacheSize();
    const qint64 cleaned = before > after ? (before - after) : 0;
    return cleaned;
}

bool PathManager::ensureDir(const QString &path)
{
    QDir dir(path);
    if (dir.exists())
    {
        return true;
    }
    return dir.mkpath(".");
}

bool PathManager::writeCacheSentinel(const QString &dirPath)
{
    const QString sentinelPath = QDir(dirPath).filePath(kCacheSentinelFile);
    const QFileInfo info(sentinelPath);
    if (info.isSymLink())
    {
        return false;
    }
    if (info.exists() && info.isFile())
    {
        return true;
    }
    QFile file(sentinelPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        return false;
    }
    file.write("datasafebox-managed-cache\n");
    file.close();
    return true;
}

bool PathManager::hasCacheSentinel(const QString &dirPath)
{
    const QFileInfo info(QDir(dirPath).filePath(kCacheSentinelFile));
    return !info.isSymLink() && info.exists() && info.isFile();
}

bool PathManager::isForbiddenCacheTarget(const QString &dirPath) const
{
    const QString cleaned = normalizeForCompare(dirPath);
    if (cleaned.isEmpty() || QDir(cleaned).isRoot() || isSystemProtectedPath(cleaned))
    {
        return true;
    }

    const QStringList forbiddenExact = {QStandardPaths::writableLocation(QStandardPaths::HomeLocation),
                                        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
                                        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
                                        QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
                                        m_rootDir,
                                        m_dataDir,
                                        QCoreApplication::applicationDirPath()};
    for (const QString &forbidden : forbiddenExact)
    {
        if (!forbidden.isEmpty() && pathsEqual(cleaned, forbidden))
        {
            return true;
        }
    }

    if (pathIsEqualOrChild(cleaned, m_dataDir) || pathIsEqualOrChild(cleaned, QCoreApplication::applicationDirPath()))
    {
        return true;
    }

    return false;
}

bool PathManager::isSafeToClearCacheDir(const QString &dirPath) const
{
    const QFileInfo info(dirPath);
    if (info.isSymLink() || !info.exists() || !info.isDir())
    {
        return false;
    }
    if (isForbiddenCacheTarget(dirPath))
    {
        return false;
    }
    return pathsEqual(dirPath, m_defaultCacheDir) || hasCacheSentinel(dirPath);
}

qint64 PathManager::calculateDirSize(const QString &path)
{
    QDir dir(path);
    if (!dir.exists())
    {
        return 0;
    }

    qint64 size = 0;
    QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext())
    {
        it.next();
        if (it.fileName() == kCacheSentinelFile)
        {
            continue;
        }
        size += it.fileInfo().size();
    }
    return size;
}

bool PathManager::clearDirContents(const QString &path, bool preserveSentinel)
{
    const QFileInfo dirInfo(path);
    if (dirInfo.isSymLink())
    {
        return false;
    }
    QDir dir(path);
    if (!dir.exists())
    {
        return true;
    }

    bool ok = true;
    const QFileInfoList entries =
        dir.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
    for (const QFileInfo &entry : entries)
    {
        if (preserveSentinel && entry.fileName() == kCacheSentinelFile)
        {
            continue;
        }
        const QString entryPath = entry.absoluteFilePath();
        if (entry.isSymLink())
        {
            ok = QFile::remove(entryPath) && ok;
        }
        else if (entry.isDir())
        {
            ok = removeDirectoryTreeSafely(entryPath) && ok;
        }
        else
        {
            ok = QFile::remove(entryPath) && ok;
        }
    }
    return ok;
}
