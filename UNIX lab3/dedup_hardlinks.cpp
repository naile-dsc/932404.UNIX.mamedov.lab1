#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <sys/stat.h>
#include <unistd.h>

struct FileInfo {
    std::string path;
    dev_t dev;
    ino_t ino;
};

void collect_files(const std::string& dir_path, std::vector<FileInfo>& files) {
    DIR* dir = ::opendir(dir_path.c_str());
    if (!dir) {
        std::cerr << "Не удалось открыть каталог '" << dir_path
                  << "': " << std::strerror(errno) << '\n';
        return;
    }

    std::vector<std::string> subdirs;
    while (struct dirent* entry = ::readdir(dir)) {
        const char* name = entry->d_name;
        if (std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0) {
            continue;
        }

        const std::string full = (dir_path == "/" ? "/" : dir_path + "/") + name;
        struct stat st {};
        if (::lstat(full.c_str(), &st) != 0) {
            std::cerr << "Ошибка lstat '" << full << "': " << std::strerror(errno) << '\n';
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            subdirs.push_back(full);
        } else if (S_ISREG(st.st_mode)) {
            files.push_back({full, st.st_dev, st.st_ino});
        }
    }
    ::closedir(dir);

    for (const std::string& sub : subdirs) {
        collect_files(sub, files);
    }
}

bool calc_sha1(const std::string& path, std::string& out_hex) {
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        std::cerr << "Ошибка open '" << path << "': " << std::strerror(errno) << '\n';
        return false;
    }

    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx || EVP_DigestInit_ex(ctx, EVP_sha1(), nullptr) != 1) {
        EVP_MD_CTX_free(ctx);
        ::close(fd);
        return false;
    }

    unsigned char buf[64 * 1024];
    ssize_t n = 0;
    while ((n = ::read(fd, buf, sizeof(buf))) != 0) {
        if (n < 0) {
            if (errno == EINTR) continue;
            std::cerr << "Ошибка read '" << path << "': " << std::strerror(errno) << '\n';
            EVP_MD_CTX_free(ctx);
            ::close(fd);
            return false;
        }
        EVP_DigestUpdate(ctx, buf, static_cast<std::size_t>(n));
    }
    ::close(fd);

    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digest_len = 0;
    EVP_DigestFinal_ex(ctx, digest, &digest_len);
    EVP_MD_CTX_free(ctx);

    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (unsigned int i = 0; i < digest_len; ++i) {
        oss << std::setw(2) << static_cast<unsigned int>(digest[i]);
    }
    out_hex = oss.str();
    return true;
}

bool replace_with_hardlink(const std::string& kept, const std::string& duplicate) {
    static unsigned long counter = 0;
    const std::size_t slash = duplicate.find_last_of('/');
    const std::string dir = (slash == std::string::npos) ? "."
                            : (slash == 0 ? "/" : duplicate.substr(0, slash));
    const std::string tmp = (dir == "/" ? "/" : dir + "/") +
        ".tmp_hl_" + std::to_string(::getpid()) + "_" + std::to_string(++counter);

    if (::link(kept.c_str(), tmp.c_str()) != 0) {
        std::cerr << "Ошибка link: " << std::strerror(errno) << '\n';
        return false;
    }
    if (::rename(tmp.c_str(), duplicate.c_str()) != 0) {
        const int err = errno;
        ::unlink(tmp.c_str());
        std::cerr << "Ошибка rename: " << std::strerror(err) << '\n';
        return false;
    }
    return true;
}

int main(int argc, char* argv[]) {
    if (argc != 2) {
        std::cerr << "Использование: " << argv[0] << " <каталог>\n";
        return 1;
    }

    std::string root = argv[1];
    while (root.size() > 1 && root.back() == '/') {
        root.pop_back();
    }

    struct stat root_st {};
    if (::stat(root.c_str(), &root_st) != 0 || !S_ISDIR(root_st.st_mode)) {
        std::cerr << "Ошибка: '" << root << "' не является доступным каталогом.\n";
        return 2;
    }

    std::vector<FileInfo> files;
    collect_files(root, files);
    std::sort(files.begin(), files.end(),
              [](const FileInfo& a, const FileInfo& b) { return a.path < b.path; });

    std::cout << "Найдено обычных файлов: " << files.size() << '\n';

    std::map<std::pair<dev_t, std::string>, FileInfo> kept_files;
    std::size_t replaced = 0;

    for (const FileInfo& file : files) {
        std::string hash;
        if (!calc_sha1(file.path, hash)) {
            continue;
        }
        std::cout << hash << "  " << file.path << '\n';

        auto [it, inserted] = kept_files.emplace(std::make_pair(file.dev, hash), file);
        if (inserted) {
            continue;
        }

        if (it->second.ino == file.ino) {
            std::cout << "  -> уже ссылается на тот же inode (" << file.ino << ")\n";
            continue;
        }

        if (replace_with_hardlink(it->second.path, file.path)) {
            ++replaced;
            std::cout << "  -> заменён жёсткой ссылкой на " << it->second.path << '\n';
        }
    }

    std::cout << "\nГотово. Заменено файлов: " << replaced << '\n';
    return 0;
}
