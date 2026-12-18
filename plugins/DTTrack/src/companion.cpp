// companion.cpp - see companion.h. Licence: GPL-3.0-or-later.
#include "companion.h"

#include "companion_files.h"
#include "drives.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace dtb::companion {

namespace {

std::string readAll(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

bool exists(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

// mkdir -p for the folders of a file path.
bool makeParents(const std::string& file)
{
    for (size_t at = 1; (at = file.find('/', at)) != std::string::npos; ++at)
    {
        const std::string dir = file.substr(0, at);
        if (mkdir(dir.c_str(), 0777) != 0 && errno != EEXIST) return false;
    }
    return true;
}

} // namespace

std::string documentsDir()
{
    for (const rec::Drive& d : rec::parseMounts(readAll("/proc/mounts")))
    {
        if (d.external) continue;
        const std::string docs = d.path + "/MPC Documents";
        if (exists(docs)) return docs;
    }
    return "";
}

std::string templatePath()
{
    const std::string docs = documentsDir();
    return docs.empty() ? "" : docs + "/Devices/DT Track/template.xtk";
}

int install()
{
    const std::string docs = documentsDir();
    if (docs.empty()) return -1;
    int wrote = 0;
    for (const File& f : kFiles)
    {
        const std::string path = docs + "/" + f.path;
        const std::string want((const char*) f.data, f.size);
        if (readAll(path) == want && exists(path)) continue;
        if (!makeParents(path)) continue;
        const std::string tmp = path + ".new";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) continue;
            out.write(want.data(), (std::streamsize) want.size());
            if (!out) continue;
        }
        if (std::rename(tmp.c_str(), path.c_str()) != 0) { std::remove(tmp.c_str()); continue; }
        if (f.executable) chmod(path.c_str(), 0755);
        ++wrote;
    }
    return wrote;
}

} // namespace dtb::companion
