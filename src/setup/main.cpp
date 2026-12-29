// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The one part of the application that runs as root, for a moment, after the user gave the password
// of an administrator (NET-25, BRW-25, CARD-6). It allows a bridge of this computer in the rules of QEMU's bridge helper, lets
// UDisks use what a program of the user shows with FUSE, and gives PCI cards to a VM and back. It has no Qt.

#include "takecards.h"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace
{

constexpr int ExitUsage = 64;
constexpr int ExitNoBridge = 66;
constexpr int ExitCannotWrite = 73;
constexpr int ExitNotRoot = 77;
constexpr int ExitDenied = 78;

constexpr const char *Folder = "/etc/qemu";
constexpr const char *Rules = "/etc/qemu/bridge.conf";
constexpr const char *FuseRules = "/etc/fuse.conf";
constexpr std::size_t MaxRules = 64UL * 1024;

int refuse(int code, const std::string &text)
{
    const std::string line = "plasma-vm-setup: " + text + '\n';
    (void)std::fputs(line.c_str(), stderr);
    return code;
}

std::string reason()
{
    return std::strerror(errno); // NOLINT(concurrency-mt-unsafe): the program has one thread
}

/// Stricter than the kernel: nothing that means something in the rules, such as "#", and not the
/// word for all bridges.
bool isPlainName(std::string_view name)
{
    constexpr std::string_view Allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-";
    return !name.empty() && name.size() <= 15 && name != "." && name != ".." && name != "all" && name.find_first_not_of(Allowed) == std::string_view::npos;
}

bool isBridge(const std::string &name)
{
    struct stat data{};
    return ::stat(("/sys/class/net/" + name + "/bridge").c_str(), &data) == 0 && S_ISDIR(data.st_mode);
}

/// Whether there is a rule with this word for the bridge.
bool hasRule(const std::string &rules, std::string_view word, const std::string &bridge)
{
    std::istringstream lines(rules);
    for (std::string line; std::getline(lines, line);) {
        std::istringstream words(line.substr(0, line.find('#')));
        std::string first;
        std::string second;
        std::string more;
        words >> first >> second >> more;
        if (first == word && (second == bridge || second == "all") && more.empty()) {
            return true;
        }
    }
    return false;
}

bool readAll(int file, std::string *text)
{
    std::array<char, 4096> part{};
    while (true) {
        const ssize_t count = ::read(file, part.data(), part.size());
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            return count == 0;
        }
        text->append(part.data(), static_cast<std::size_t>(count));
        if (text->size() > MaxRules) {
            errno = EFBIG;
            return false;
        }
    }
}

/// Opens a file with rules and reads it, or says what is wrong and gives -1.
int openRules(const char *path, std::string *rules)
{
    // The rights and the owner of a file that exists stay as they are.
    const int file = ::open(path, O_RDWR | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0644);
    struct stat data{};
    if (file < 0 || ::fstat(file, &data) != 0 || !S_ISREG(data.st_mode)) {
        (void)refuse(0, std::string("cannot open ") + path + ": " + (file < 0 ? reason() : "not a file"));
        return -1;
    }
    if (!readAll(file, rules)) {
        (void)refuse(0, std::string("cannot read ") + path + ": " + reason());
        return -1;
    }
    return file;
}

int addLine(int file, const char *path, const std::string &rules, const std::string &added)
{
    const std::string line = std::string(rules.empty() || rules.ends_with('\n') ? "" : "\n") + added + '\n';
    if (::write(file, line.data(), line.size()) != static_cast<ssize_t>(line.size()) || ::fsync(file) != 0) {
        return refuse(ExitCannotWrite, std::string("cannot write ") + path + ": " + reason());
    }
    ::close(file);
    return 0;
}

int allowBridge(const std::string &bridge)
{
    if (!isPlainName(bridge)) {
        return refuse(ExitUsage, "this cannot be the name of a bridge");
    }
    if (!isBridge(bridge)) {
        return refuse(ExitNoBridge, "this computer has no bridge named " + bridge);
    }
    ::umask(022);
    if (::mkdir(Folder, 0755) != 0 && errno != EEXIST) {
        return refuse(ExitCannotWrite, std::string("cannot make ") + Folder + ": " + reason());
    }
    std::string rules;
    const int file = openRules(Rules, &rules);
    if (file < 0) {
        return ExitCannotWrite;
    }
    if (hasRule(rules, "deny", bridge)) {
        return refuse(ExitDenied, std::string(Rules) + " has a line that denies this bridge. An administrator put it there, so it stays.");
    }
    return hasRule(rules, "allow", bridge) ? 0 : addLine(file, Rules, rules, "allow " + bridge);
}

/// UDisks may then use what a program of the user shows with FUSE (BRW-25).
int shareFuse()
{
    ::umask(022);
    std::string rules;
    const int file = openRules(FuseRules, &rules);
    if (file < 0) {
        return ExitCannotWrite;
    }
    std::istringstream lines(rules);
    for (std::string line; std::getline(lines, line);) {
        std::istringstream words(line);
        std::string first;
        std::string more;
        words >> first >> more;
        if (first == "user_allow_other" && more.empty()) {
            return 0;
        }
    }
    return addLine(file, FuseRules, rules, "user_allow_other");
}

} // namespace

int main(int argc, char **argv)
{
    const std::vector<std::string> arguments(argv, argv + argc);
    const bool isBridge = arguments.size() == 3 && arguments.at(1) == "allow-bridge";
    const bool isFuse = arguments.size() == 2 && arguments.at(1) == "share-fuse";
    const bool isTake = arguments.size() > 2 && arguments.at(1) == "take-cards";
    const bool isReturn = arguments.size() > 2 && arguments.at(1) == "return-cards";
    if (!isBridge && !isFuse && !isTake && !isReturn) {
        return refuse(ExitUsage, "usage: plasma-vm-setup allow-bridge <bridge>, share-fuse, take-cards <MiB of memory> <card>..., or return-cards ...");
    }
    if (::geteuid() != 0) {
        return refuse(ExitNotRoot, "only root can do this; the application starts it through pkexec");
    }
    if (isTake || isReturn) {
        const std::vector<std::string> rest(arguments.begin() + 2, arguments.end());
        return isTake ? TakeCards::take(rest) : TakeCards::giveBack(rest);
    }
    return isFuse ? shareFuse() : allowBridge(arguments.at(2));
}
