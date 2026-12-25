#ifndef ARCHIVEJOB_H
#define ARCHIVEJOB_H

#include <Core/FileJob.h>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct archive;

/// The formats files are compressed in (see ArchiveJob::Compress).
enum class ArchiveFormat { Zip, SevenZip, TarGzip, TarXz, TarZstd, TarBzip2 };

/// How much they're compressed: the more, the slower.
enum class ArchiveLevel { Fastest, Normal, Smallest };

struct ArchiveFormatInfo
{
    ArchiveFormat format;
    const char *name;      ///< "ZIP"
    const char *extension; ///< ".zip"
};

/// In the order they're offered.
inline constexpr ArchiveFormatInfo ArchiveFormats[]
{
    { ArchiveFormat::Zip,      "ZIP",           ".zip" },
    { ArchiveFormat::SevenZip, "7-Zip",         ".7z" },
    { ArchiveFormat::TarGzip,  "TAR (gzip)",    ".tar.gz" },
    { ArchiveFormat::TarXz,    "TAR (XZ)",      ".tar.xz" },
    { ArchiveFormat::TarZstd,  "TAR (Zstandard)", ".tar.zst" },
    { ArchiveFormat::TarBzip2, "TAR (bzip2)",   ".tar.bz2" },
};

/**
 * @brief An archive being expanded, or files being compressed into one (libarchive), in a thread.
 *
 * What it makes is written in a hidden temporary folder (or file) next to where it goes, and only
 * takes its place once it's complete: cancelled or failed, nothing is left. Files already there are
 * never replaced ("Photos 2" is made instead).
 */
class ArchiveJob final : public FileJob
{
public:
    enum class Kind { Expand, Compress };

    /**
     * @brief Expands @p file into @p dir: a single item as it is, several in a folder named after
     *        the archive (like macOS's Archive Utility).
     */
    static std::unique_ptr<ArchiveJob> Expand(const std::filesystem::path &file, const std::filesystem::path &dir) noexcept;

    /// Compresses @p files (and what's in them) into @p dir, as @p name and the format's extension.
    static std::unique_ptr<ArchiveJob> Compress(const std::vector<std::filesystem::path> &files, const std::filesystem::path &dir,
                                                const std::string &name, ArchiveFormat format, ArchiveLevel level) noexcept;

    /**
     * @brief Deletes, in the background, the temporary files of the jobs that couldn't (Desk was
     *        killed, or the session ended). To be called before making any.
     *
     * While a job runs, a link to them is in `$XDG_STATE_HOME/cz-desk/archives`.
     */
    static void DeleteLeftovers() noexcept;

    ~ArchiveJob() { stop(); }

    /// Where it's made.
    const std::filesystem::path &dir() const noexcept { return m_dir; }

    /// What was made (State::Finished).
    const std::filesystem::path &result() const noexcept { return m_result; }

    std::string title() const noexcept override;
    std::string failureTitle() const noexcept override;
    std::string preparing() const noexcept override { return m_kind == Kind::Expand ? "Opening the archive…" : "Preparing the files…"; }
    std::string windowTitle() const noexcept override { return "Archive Utility"; }
    std::vector<std::string> icons() const noexcept override { return { "package-x-generic", "application-zip", "application-x-archive" }; }

    bool wantsPassword(bool &wrong) noexcept override;
    void setPassword(const std::string &password) noexcept override;
    std::string passwordTitle() const noexcept override;

private:
    ArchiveJob(Kind kind) noexcept : m_kind(kind) {}

    void wake() noexcept override;

    // In the thread
    bool run() noexcept override;
    bool expand() noexcept;
    bool expandTo(const std::filesystem::path &dir, bool &raw) noexcept;
    bool compress() noexcept;
    bool compressTo(int fd, const std::vector<std::pair<std::filesystem::path, std::string>> &files) noexcept;
    using FileJob::fail;
    bool fail(archive *a) noexcept;
    static const char *AskPassword(archive *a, void *data) noexcept;
    static Int64 Write(archive *a, void *data, const void *buffer, size_t size) noexcept;

    const Kind m_kind;
    std::filesystem::path m_file, m_dir, m_result;
    std::vector<std::filesystem::path> m_files;
    std::string m_name, m_baseName; // The archive's file name, and without the extension
    std::string m_content; // The folder it's expanded to first
    ArchiveFormat m_format { ArchiveFormat::Zip };
    ArchiveLevel m_level { ArchiveLevel::Normal };
    int m_fd { -1 }; // Written by Write()

    std::mutex m_passwordMutex;
    std::condition_variable m_passwordCondition;
    std::string m_password;
    UInt32 m_passwordsAsked { 0 };
    bool m_waitsPassword { false };
};

#endif // ARCHIVEJOB_H
