// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "takecards.h"

#include "cards.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <linux/if_link.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <optional>
#include <poll.h>
#include <spawn.h>
#include <sstream>
#include <string_view>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace TakeCards
{

namespace
{

constexpr int ExitUsage = 64;
constexpr int ExitFailed = 73;

constexpr const char *StateFolder = "/run/plasma-virtual-machines";
constexpr const char *Vfio = "vfio-pci";
constexpr std::size_t MaxCards = 16;
constexpr int MaxParts = 256;
constexpr long MaxLockedMiB = 64L * 1024 * 1024;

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

int problem(const std::string &word, const std::string &address, const std::string &detail)
{
    const std::string line = "problem " + word + ' ' + address + ' ' + detail + '\n';
    (void)std::fputs(line.c_str(), stdout);
    return ExitProblem;
}

template<typename Number>
std::optional<Number> toNumber(std::string_view text, int base = 10)
{
    Number value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (text.empty() || error != std::errc() || end != text.data() + text.size()) {
        return {};
    }
    return value;
}

std::vector<std::string> split(const std::string &text, char separator)
{
    std::vector<std::string> parts;
    std::istringstream stream(text);
    for (std::string part; std::getline(stream, part, separator);) {
        parts.push_back(part);
    }
    return parts;
}

/// Writes one word into a file of the kernel, which must be there.
bool put(const std::string &path, const std::string &text)
{
    const int file = ::open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (file < 0) {
        return false;
    }
    const bool done = ::write(file, text.data(), text.size()) == static_cast<ssize_t>(text.size());
    const int error = errno;
    ::close(file);
    errno = error;
    return done;
}

/// Runs a program of the system without the environment of the user.
bool run(const std::vector<std::string> &command)
{
    std::vector<std::string> copy = command;
    std::vector<char *> arguments;
    arguments.reserve(copy.size() + 1);
    for (std::string &argument : copy) {
        arguments.push_back(argument.data());
    }
    arguments.push_back(nullptr);
    std::string path = "PATH=/usr/sbin:/usr/bin:/sbin:/bin";
    std::array<char *, 2> environment{path.data(), nullptr};
    // What it writes would be taken for the answer of this program.
    posix_spawn_file_actions_t files{};
    if (::posix_spawn_file_actions_init(&files) != 0) {
        return false;
    }
    ::posix_spawn_file_actions_adddup2(&files, STDERR_FILENO, STDOUT_FILENO);
    pid_t child = 0;
    const int started = ::posix_spawn(&child, copy.front().c_str(), &files, nullptr, arguments.data(), environment.data());
    ::posix_spawn_file_actions_destroy(&files);
    if (started != 0) {
        return false;
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            return false;
        }
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/// The first of these programs that is there. They are never searched along a path that the user gives.
std::string program(const std::string &name)
{
    for (const char *folder : {"/usr/bin/", "/usr/sbin/", "/bin/", "/sbin/"}) {
        if (::access((folder + name).c_str(), X_OK) == 0) {
            return folder + name;
        }
    }
    return {};
}

/// Only one of these programs changes cards at a time.
class Turn
{
public:
    Turn()
    {
        ::umask(022);
        if (::mkdir(StateFolder, 0755) != 0 && errno != EEXIST) {
            return;
        }
        m_file = ::open((std::string(StateFolder) + "/cards.lock").c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
        while (m_file >= 0 && ::flock(m_file, LOCK_EX) != 0) {
            if (errno != EINTR) {
                ::close(m_file);
                m_file = -1;
            }
        }
    }
    ~Turn()
    {
        if (m_file >= 0) {
            ::close(m_file);
        }
    }
    Turn(const Turn &) = delete;
    Turn &operator=(const Turn &) = delete;
    Turn(Turn &&) = delete;
    Turn &operator=(Turn &&) = delete;

    [[nodiscard]] bool has() const
    {
        return m_file >= 0;
    }

private:
    int m_file = -1;
};

struct Process {
    pid_t number = 0;
    /// Together with the number it is one process for ever.
    unsigned long long started = 0;
    uid_t user = 0;
};

std::optional<Process> process(pid_t number)
{
    const std::string place = "/proc/" + std::to_string(number);
    struct stat data{};
    std::ifstream file(place + "/stat");
    std::string text;
    std::getline(file, text);
    const std::size_t end = text.rfind(')');
    if (::stat(place.c_str(), &data) != 0 || end == std::string::npos) {
        return {};
    }
    // The name before the bracket can have anything in it. The start time is number 22, the state after the bracket number 3.
    const std::vector<std::string> fields = split(text.substr(end + 2), ' ');
    constexpr std::size_t StartField = 19;
    const auto started = fields.size() > StartField ? toNumber<unsigned long long>(fields.at(StartField)) : std::nullopt;
    if (!started) {
        return {};
    }
    return Process{.number = number, .started = *started, .user = data.st_uid};
}

struct Wanted {
    bool part = false;
    std::string address;
    std::uint32_t vendor = 0;
    std::uint32_t device = 0;
    int make = 0;
    std::string mac;
};

bool isMac(std::string_view text)
{
    if (text.size() != 17) {
        return false;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool right = i % 3 == 2 ? text.at(i) == ':' : std::string_view("0123456789abcdef").contains(text.at(i));
        if (!right) {
            return false;
        }
    }
    // Not the address of a group.
    return (toNumber<unsigned>(text.substr(0, 2), 16).value_or(1) & 1U) == 0;
}

std::optional<Wanted> parse(const std::string &text)
{
    const std::vector<std::string> fields = split(text, '=');
    const bool part = fields.size() == 5 && fields.at(0) == "part";
    if (!part && (fields.size() != 3 || fields.at(0) != "card")) {
        return {};
    }
    const std::vector<std::string> numbers = split(fields.at(2), ':');
    if (!Cards::isAddress(fields.at(1)) || numbers.size() != 2 || numbers.at(0).size() != 4 || numbers.at(1).size() != 4) {
        return {};
    }
    const auto vendor = toNumber<std::uint32_t>(numbers.at(0), 16);
    const auto device = toNumber<std::uint32_t>(numbers.at(1), 16);
    if (!vendor || !device) {
        return {};
    }
    Wanted wanted{.part = part, .address = fields.at(1), .vendor = *vendor, .device = *device, .make = 0, .mac = {}};
    if (part) {
        const auto make = toNumber<int>(fields.at(3));
        if (!make || *make < 1 || *make > MaxParts || (fields.at(4) != "-" && !isMac(fields.at(4)))) {
            return {};
        }
        wanted.make = *make;
        wanted.mac = fields.at(4) == "-" ? std::string() : fields.at(4);
    }
    return wanted;
}

/// Whether something of this computer uses the disk. The kernel knows it best: it does not open a disk for one program alone when it
/// is mounted, swap, or part of something else.
bool isDiskUsed(const std::string &disk)
{
    const int file = ::open(("/dev/" + disk).c_str(), O_RDONLY | O_EXCL | O_NONBLOCK | O_CLOEXEC);
    if (file < 0) {
        // An empty card reader is not in use.
        return errno != ENOMEDIUM && errno != ENXIO;
    }
    ::close(file);
    return false;
}

std::string madePartsFile(const std::string &address)
{
    return std::string(StateFolder) + "/parts-" + address;
}

/// Whether drivers of this computer take new parts of a card. One character, for the file above.
std::string_view takesParts(const std::string &folder)
{
    std::ifstream file(folder + "/sriov_drivers_autoprobe");
    std::string text;
    std::getline(file, text);
    return text == "0" ? "0" : "1";
}

/// Divides the card. While the parts are there, no driver of this computer takes one: udev loads the driver only after a moment.
bool makeParts(const Cards::Computer &computer, const Cards::Function &card, int count)
{
    const std::string folder = computer.folder(card.address);
    // Written before the parts are there, so that they never stay without a trace.
    const int file = ::open(madePartsFile(card.address).c_str(), O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0644);
    const std::string before(takesParts(folder));
    const bool written = file >= 0 && ::write(file, before.data(), before.size()) == static_cast<ssize_t>(before.size());
    if (file >= 0) {
        ::close(file);
    }
    if (!written) {
        return false;
    }
    (void)put(folder + "/sriov_drivers_autoprobe", "0");
    const bool made = put(folder + "/sriov_numvfs", std::to_string(std::min(count, card.maxParts)));
    const int error = errno;
    if (!made) {
        (void)put(folder + "/sriov_drivers_autoprobe", before);
        ::unlink(madePartsFile(card.address).c_str());
    }
    errno = error;
    return made;
}

/// Takes the parts away that makeParts() made, when nobody uses one (CARD-14).
void removeParts(const Cards::Computer &computer, const std::string &address)
{
    const std::vector<Cards::Function> parts = computer.partsOf(address);
    const bool used = std::ranges::any_of(parts, [](const Cards::Function &part) {
        return !part.driver.empty();
    });
    if (::access(madePartsFile(address).c_str(), F_OK) != 0 || used) {
        return;
    }
    if (parts.empty() || put(computer.folder(address) + "/sriov_numvfs", "0")) {
        std::ifstream file(madePartsFile(address));
        std::string before;
        std::getline(file, before);
        (void)put(computer.folder(address) + "/sriov_drivers_autoprobe", before == "0" ? "0" : "1");
        ::unlink(madePartsFile(address).c_str());
    }
}

/// Tells a network card which address one of its parts has. The guest cannot take another one.
bool setPartAddress(const std::string &interface, int part, const std::string &mac)
{
    struct Request {
        nlmsghdr header;
        ifinfomsg link;
        std::array<char, 256> attributes;
    };
    Request request{};
    request.header.nlmsg_type = RTM_SETLINK;
    request.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    request.link.ifi_family = AF_UNSPEC;
    request.link.ifi_index = static_cast<int>(::if_nametoindex(interface.c_str()));
    if (request.link.ifi_index == 0) {
        return false;
    }

    ifla_vf_mac address{};
    address.vf = static_cast<std::uint32_t>(part);
    const std::vector<std::string> bytes = split(mac, ':');
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        address.mac[i] = toNumber<std::uint8_t>(bytes.at(i), 16).value_or(0); // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index)
    }
    // Three attributes, each inside the one before: the list of parts, a part, its address.
    const std::array<unsigned short, 3> types{IFLA_VFINFO_LIST | NLA_F_NESTED, IFLA_VF_INFO | NLA_F_NESTED, IFLA_VF_MAC};
    char *place = request.attributes.data();
    for (std::size_t i = 0; i < types.size(); ++i) {
        rtattr attribute{};
        attribute.rta_type = types.at(i);
        attribute.rta_len = static_cast<unsigned short>(RTA_LENGTH(sizeof address) + (RTA_LENGTH(0) * (types.size() - 1 - i)));
        std::memcpy(place, &attribute, sizeof attribute);
        place += RTA_LENGTH(0);
    }
    std::memcpy(place, &address, sizeof address);
    place += sizeof address;
    request.header.nlmsg_len = static_cast<std::uint32_t>(NLMSG_LENGTH(sizeof request.link) + static_cast<std::size_t>(place - request.attributes.data()));

    const int socket = ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
    if (socket < 0) {
        return false;
    }
    struct Answer {
        nlmsghdr header;
        nlmsgerr error;
        std::array<char, 512> rest;
    };
    Answer answer{};
    const bool sent = ::send(socket, &request, request.header.nlmsg_len, 0) == static_cast<ssize_t>(request.header.nlmsg_len)
        && ::recv(socket, &answer, sizeof answer, 0) >= static_cast<ssize_t>(NLMSG_LENGTH(sizeof(nlmsgerr)));
    ::close(socket);
    if (!sent || answer.header.nlmsg_type != NLMSG_ERROR) {
        return false;
    }
    errno = -answer.error.error;
    return answer.error.error == 0;
}

std::string driverOf(const Cards::Computer &computer, const std::string &address)
{
    std::array<char, 256> target{};
    const ssize_t length = ::readlink((computer.folder(address) + "/driver").c_str(), target.data(), target.size());
    const std::string path(target.data(), length > 0 ? static_cast<std::size_t>(length) : 0);
    return path.substr(path.rfind('/') + 1);
}

bool bindToVfio(const Cards::Computer &computer, const std::string &address)
{
    const std::string folder = computer.folder(address);
    if (driverOf(computer, address) == Vfio) {
        return true;
    }
    if (!put(folder + "/driver_override", Vfio)) {
        return false;
    }
    if (!driverOf(computer, address).empty() && !put(folder + "/driver/unbind", address)) {
        return false;
    }
    return put("/sys/bus/pci/drivers_probe", address) && driverOf(computer, address) == Vfio;
}

void bindBack(const Cards::Computer &computer, const std::string &address, const std::string &driver)
{
    const std::string folder = computer.folder(address);
    if (driver == Vfio) {
        // It was kept free since the start of the computer. Only the rights go back.
        const std::vector<Cards::Function> functions = computer.all();
        const auto found = std::ranges::find(functions, address, &Cards::Function::address);
        if (found != functions.end() && !found->group.empty()) {
            (void)::lchown(("/dev/vfio/" + found->group).c_str(), 0, 0);
        }
        return;
    }
    (void)put(folder + "/driver_override", "\n");
    if (driverOf(computer, address) == Vfio) {
        (void)put(folder + "/driver/unbind", address);
    }
    if (!driver.empty() && driverOf(computer, address).empty()) {
        (void)put("/sys/bus/pci/drivers_probe", address);
    }
}

/// Starts giveBack() as a service of the system.
bool startService(const Process &user, const std::vector<std::string> &functions)
{
    std::array<char, 4096> self{};
    const ssize_t length = ::readlink("/proc/self/exe", self.data(), self.size());
    const std::string systemdRun = program("systemd-run");
    if (length <= 0 || static_cast<std::size_t>(length) == self.size() || systemdRun.empty()) {
        return false;
    }
    std::vector<std::string> command{
        systemdRun,
        "--system",
        "--quiet",
        "--collect",
        "--unit=plasma-vm-cards-" + std::to_string(user.number) + '-' + std::to_string(user.started),
        "--description=Gives the cards of a virtual machine back to this computer",
        "--service-type=exec",
        "--property=Restart=on-failure",
        "--property=ProtectHome=yes",
        "--property=ProtectSystem=strict",
        std::string("--property=ReadWritePaths=") + StateFolder,
        "--property=PrivateNetwork=yes",
        "--property=MemoryMax=64M",
        "--",
        std::string(self.data(), static_cast<std::size_t>(length)),
        "return-cards",
        std::to_string(user.number),
        std::to_string(user.started),
    };
    command.insert(command.end(), functions.begin(), functions.end());
    return run(command);
}

/// Waits a moment for the device of a group, and gives it to the user.
bool giveGroup(const std::string &group, uid_t user)
{
    const std::string path = "/dev/vfio/" + group;
    for (int i = 0; i < 50; ++i) {
        struct stat data{};
        if (::lstat(path.c_str(), &data) == 0) {
            return S_ISCHR(data.st_mode) && ::lchown(path.c_str(), user, static_cast<gid_t>(-1)) == 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}

/// The functions that one card gives to the VM.
struct Chosen {
    std::vector<Cards::Function> functions;
    int exitCode = 0;
};

Chosen refused(int code)
{
    return {.functions = {}, .exitCode = code};
}

Chosen chooseCard(const Cards::Computer &computer, const Wanted &wanted)
{
    if (const Cards::Judgement judged = computer.judge(wanted.address); judged.obstacle != Cards::Obstacle::None) {
        return refused(problem(std::string(Cards::word(judged.obstacle)), wanted.address, judged.detail));
    }
    Chosen chosen{.functions = computer.functionsOf(wanted.address), .exitCode = 0};
    for (const Cards::Function &function : chosen.functions) {
        for (const std::string &disk : computer.disksOf(function.address)) {
            if (isDiskUsed(disk)) {
                return refused(problem("disk", wanted.address, disk));
            }
        }
        if (function.parts > 0) {
            return refused(problem("divided", wanted.address, {}));
        }
    }
    return chosen;
}

Chosen choosePart(const Cards::Computer &computer, const Wanted &wanted, const std::vector<std::string> &taken)
{
    if (const Cards::Judgement judged = computer.judgeDividing(wanted.address); judged.obstacle != Cards::Obstacle::None) {
        return refused(problem(std::string(Cards::word(judged.obstacle)), wanted.address, judged.detail));
    }
    const std::vector<std::string> interfaces = computer.interfacesOf(wanted.address);
    if (!wanted.mac.empty() && std::ranges::none_of(interfaces, [&computer](const std::string &interface) {
            return computer.isUp(interface);
        })) {
        return refused(problem("port-off", wanted.address, interfaces.empty() ? std::string() : interfaces.front()));
    }
    std::vector<Cards::Function> parts = computer.partsOf(wanted.address);
    if (parts.empty()) {
        const std::vector<Cards::Function> functions = computer.all();
        const auto card = std::ranges::find(functions, wanted.address, &Cards::Function::address);
        if (card == functions.end() || !makeParts(computer, *card, wanted.make)) {
            return refused(refuse(ExitFailed, "the card " + wanted.address + " could not be divided: " + reason()));
        }
        parts = computer.partsOf(wanted.address);
    }
    const auto free = std::ranges::find_if(parts, [&computer, &taken](const Cards::Function &part) {
        return computer.isFree(part) && !std::ranges::contains(taken, part.address);
    });
    if (free == parts.end()) {
        return refused(problem(std::string(Cards::word(Cards::Obstacle::NoFreePart)), wanted.address, std::to_string(parts.size())));
    }
    const std::vector<Cards::Function> everything = computer.all();
    const auto other = std::ranges::find_if(everything, [&free](const Cards::Function &present) {
        return present.group == free->group && present.address != free->address && present.type >> 8U != 0x0604;
    });
    if (free->group.empty() || other != everything.end()) {
        return refused(problem("shared-group", wanted.address, free->group.empty() ? std::string() : other->address));
    }
    if (!wanted.mac.empty() && !setPartAddress(interfaces.front(), static_cast<int>(std::distance(parts.begin(), free)), wanted.mac)) {
        return refused(refuse(ExitFailed, "the part of " + interfaces.front() + " could not get its MAC address: " + reason()));
    }
    return {.functions = {*free}, .exitCode = 0};
}

/// The user who started pkexec, and the process that waits for this one: the launcher, which becomes QEMU.
std::optional<Process> asker()
{
    const char *const user = std::getenv("PKEXEC_UID"); // NOLINT(concurrency-mt-unsafe): the program has one thread
    const auto number = user == nullptr ? std::nullopt : toNumber<uid_t>(user);
    const std::optional<Process> parent = process(::getppid());
    if (!number || !parent || parent->user != *number || *number == 0) {
        return {};
    }
    return parent;
}

int takeAll(const Process &user, long lockedMiB, const std::vector<Wanted> &cards)
{
    const Cards::Computer computer;
    std::vector<Cards::Function> functions;
    std::vector<std::string> taken;
    std::string answer;
    // Everything is judged before anything is taken (CARD-7). Dividing a card takes nothing from this computer.
    for (const Wanted &wanted : cards) {
        const std::vector<Cards::Function> present = computer.functionsOf(wanted.address);
        const auto card = std::ranges::find(present, wanted.address, &Cards::Function::address);
        if (card != present.end() && (card->vendor != wanted.vendor || card->device != wanted.device)) {
            return problem("other-card", wanted.address, {});
        }
        Chosen chosen = wanted.part ? choosePart(computer, wanted, taken) : chooseCard(computer, wanted);
        if (chosen.exitCode != 0) {
            for (const Wanted &before : cards) {
                if (before.part) {
                    removeParts(computer, before.address);
                }
            }
            return chosen.exitCode;
        }
        answer += (wanted.part ? chosen.functions.front().address : wanted.address) + '\n';
        for (Cards::Function &function : chosen.functions) {
            if (std::ranges::contains(taken, function.address)) {
                return refuse(ExitUsage, "a card was given twice");
            }
            taken.push_back(function.address);
            functions.push_back(std::move(function));
        }
    }

    if (const std::string modprobe = program("modprobe"); ::access("/sys/bus/pci/drivers/vfio-pci", F_OK) != 0 && !modprobe.empty()) {
        (void)run({modprobe, Vfio});
    }
    if (::access("/sys/bus/pci/drivers/vfio-pci", F_OK) != 0) {
        return problem("no-vfio", cards.front().address, {});
    }

    // First the service that gives them back, so that it also does when this program stops halfway.
    std::vector<std::string> back;
    back.reserve(functions.size());
    for (const Cards::Function &function : functions) {
        back.push_back(function.address + '=' + function.driver);
    }
    if (!startService(user, back)) {
        return refuse(ExitFailed, "the service that gives the cards back could not be started");
    }

    for (const Cards::Function &function : functions) {
        if (!bindToVfio(computer, function.address)) {
            return refuse(ExitFailed, "the card " + function.address + " could not be taken from its driver: " + reason());
        }
    }
    for (const Cards::Function &function : functions) {
        if (!giveGroup(function.group, user.user)) {
            return refuse(ExitFailed, "the card " + function.address + " did not appear for virtual machines: " + reason());
        }
    }

    // The memory that a card can reach has to stay in its place (CARD-10).
    const rlim_t bytes = static_cast<rlim_t>(lockedMiB) * 1024 * 1024;
    const rlimit limit{.rlim_cur = bytes, .rlim_max = bytes};
    if (::prlimit(user.number, RLIMIT_MEMLOCK, &limit, nullptr) != 0) {
        return refuse(ExitFailed, "the virtual machine could not be allowed to lock its memory: " + reason());
    }
    (void)std::fputs(answer.c_str(), stdout);
    return 0;
}

} // namespace

int take(const std::vector<std::string> &arguments)
{
    const auto locked = arguments.empty() ? std::nullopt : toNumber<long>(arguments.front());
    if (!locked || *locked < 1 || *locked > MaxLockedMiB || arguments.size() < 2 || arguments.size() > MaxCards + 1) {
        return refuse(ExitUsage, "usage: plasma-vm-setup take-cards <MiB of memory> <card>...");
    }
    std::vector<Wanted> cards;
    for (std::size_t i = 1; i < arguments.size(); ++i) {
        const std::optional<Wanted> wanted = parse(arguments.at(i));
        if (!wanted) {
            return refuse(ExitUsage, "this is not a card: " + arguments.at(i));
        }
        cards.push_back(*wanted);
    }
    const std::optional<Process> user = asker();
    if (!user) {
        return refuse(ExitUsage, "this has to be started with pkexec, by the program that gets the cards");
    }
    const Turn turn;
    if (!turn.has()) {
        return refuse(ExitFailed, std::string("cannot use ") + StateFolder + ": " + reason());
    }
    return takeAll(*user, *locked, cards);
}

int giveBack(const std::vector<std::string> &arguments)
{
    const auto number = arguments.size() < 3 ? std::nullopt : toNumber<pid_t>(arguments.at(0));
    const auto started = arguments.size() < 3 ? std::nullopt : toNumber<unsigned long long>(arguments.at(1));
    if (!number || !started) {
        return refuse(ExitUsage, "usage: plasma-vm-setup return-cards <process> <start time> <address>=<driver>...");
    }
    std::vector<std::vector<std::string>> functions;
    for (std::size_t i = 2; i < arguments.size(); ++i) {
        std::vector<std::string> fields = split(arguments.at(i), '=');
        if (fields.empty() || fields.size() > 2 || !Cards::isAddress(fields.front())) {
            return refuse(ExitUsage, "this is not a card: " + arguments.at(i));
        }
        fields.resize(2);
        functions.push_back(std::move(fields));
    }

    // The number of a process can be given to another one later, but not while this file is open.
    const int file = static_cast<int>(::syscall(SYS_pidfd_open, *number, 0U));
    const std::optional<Process> present = process(*number);
    if (file >= 0 && present && present->started == *started) {
        pollfd wait{.fd = file, .events = POLLIN, .revents = 0};
        while (::poll(&wait, 1, -1) < 0) {
            if (errno != EINTR) {
                return refuse(ExitFailed, "cannot wait for the virtual machine: " + reason());
            }
        }
    }

    const Turn turn;
    const Cards::Computer computer;
    const std::vector<Cards::Function> everything = computer.all();
    for (const std::vector<std::string> &function : functions) {
        bindBack(computer, function.at(0), function.at(1));
    }
    for (const std::vector<std::string> &function : functions) {
        const auto card = std::ranges::find(everything, function.at(0), &Cards::Function::address);
        if (card != everything.end() && !card->partOf.empty()) {
            removeParts(computer, card->partOf);
        }
    }
    return 0;
}

} // namespace TakeCards
