//
//  filesystemImpl.cpp
//  Player
//
//  Created by ゾロアーク on 11/21/20.
//

#include <SDL_filesystem.h>

#include "filesystemImpl.h"
#include "util/exception.h"
#include "util/debugwriter.h"

#ifdef MKXPZ_EXP_FS
#include <experimental/filesystem>
namespace fs = std::experimental::filesystem;
#else
#include "ghc/filesystem.hpp"
namespace fs = ghc::filesystem;
#endif

#include <fstream>

// https://stackoverflow.com/questions/12774207/fastest-way-to-check-if-a-file-exist-using-standard-c-c11-c
bool filesystemImpl::fileExists(const char *path) {
    fs::path stdPath(path);
    return (fs::exists(stdPath) && !fs::is_directory(stdPath));
}


// https://stackoverflow.com/questions/2912520/read-file-contents-into-a-string-in-c
std::string filesystemImpl::contentsOfFileAsString(const char *path) {
    std::string ret;
    try {
        std::ifstream ifs(path);
        ret = std::string ( (std::istreambuf_iterator<char>(ifs) ),
                       (std::istreambuf_iterator<char>()    ) );
    } catch (...) {
        throw Exception(Exception::NoFileError, "Failed to read file at %s", path);
    }

    return ret;
}

// chdir and getcwd do not support unicode on Windows
bool filesystemImpl::setCurrentDirectory(const char *path) {
    fs::path stdPath(path);
    fs::current_path(stdPath);
    bool ret;

    try {
        ret = fs::equivalent(fs::current_path(), stdPath);
    } catch (...) {
        Debug() << "Failed to check current path." << path;
        ret = false;
    }
    return ret;
}

std::string filesystemImpl::getCurrentDirectory() {
    std::string ret;
    try {
        ret = std::string(fs::current_path().string());
    } catch (...) {
        throw Exception(Exception::MKXPError, "Failed to retrieve current path");
    }
    return ret;
}


#ifdef __SWITCH__
/* "game:/a/../b" -> "game:/b". std::filesystem calls a device path
 * relative (no leading slash) and put the current folder, itself
 * "game:/", in front: System.data_directory became "game:/game:/", and
 * Infinite Fusion's data_directory + "keybindings.mkxp1" an invalid path.
 * A trailing slash is kept, as for SDL_GetPrefPath's paths on PC. */
static std::string nxNormalizeDevicePath(const char *path, bool absolute)
{
    std::string in(path);
    for (char &c : in)
        if (c == '\\')
            c = '/';
    size_t colon = in.find(':');
    size_t slash = in.find('/');
    if (colon == std::string::npos || (slash != std::string::npos && slash < colon)) {
        if (!absolute || (!in.empty() && in[0] == '/'))
            return "";
        std::string cwd = fs::current_path().string();
        if (cwd.find(':') == std::string::npos)
            return "";
        if (!cwd.empty() && cwd.back() != '/')
            cwd += '/';
        in = cwd + in;
        colon = in.find(':');
    }
    std::string rest = in.substr(colon + 1);
    size_t lead = rest.find_first_not_of('/');
    rest = "/" + (lead == std::string::npos ? std::string() : rest.substr(lead));
    std::string norm = fs::path(rest).lexically_normal().string();
    return in.substr(0, colon + 1) + norm;
}
#endif

std::string filesystemImpl::normalizePath(const char *path, bool preferred, bool absolute) {
    fs::path stdPath(path);
#ifdef __SWITCH__
    {
        std::string dev = nxNormalizeDevicePath(path, absolute);
        if (!dev.empty())
            return dev;
    }
#endif
    
    if (!stdPath.is_absolute() && absolute)
        stdPath = fs::current_path() / stdPath;

    stdPath = stdPath.lexically_normal();
    std::string ret(stdPath);
    for (size_t i = 0; i < ret.length(); i++) {
        char sep;
        char sep_alt;
#if defined(__WIN32__)
        if (preferred) {
            sep = '\\';
            sep_alt = '/';
        }
        else
#endif
        {
            sep = '/';
            sep_alt = '\\';
        }
        
        if (ret[i] == sep_alt)
            ret[i] = sep;
    }
    return ret;
}

std::string filesystemImpl::getDefaultGameRoot() {
#ifdef MKXPZ_RETRO
    return "/"; // TODO: implement
#else
    char *p = SDL_GetBasePath();
    std::string ret(p);
    SDL_free(p);
    return ret;
#endif // MKXPZ_RETRO
}
