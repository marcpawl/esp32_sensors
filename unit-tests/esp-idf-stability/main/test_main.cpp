// Layer -1: the ESP-IDF stability suite.
//
// The `linux` target emulates flash with a file. By default that file is a
// fresh temporary created per process, so NVS does not survive a restart;
// pointing `esp_partition_get_file_mmap_ctrl_input()` at a real file makes it
// survive. That accessor and control struct are `esp_private`, so this suite
// is the tripwire for an ESP-IDF upgrade:
//
//   * the build fails here first if the accessor, the struct, or a field is
//     renamed or removed, because the code below names all of them;
//   * the runtime phases prove the semantics still hold: a committed write is
//     visible to a later process, survives a killed writer, and is absent when
//     no flash file is configured.
//
// It is a standalone project rather than a case in `unit-tests-linux` so that
// `scripts/dev.py test-linux` builds and runs it before every other suite.
//
// Each child is a fresh `exec` of this same ELF. A forked child would inherit
// the parent's mapping and could pass without any persistence at all, which is
// the bug this suite exists to catch.

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_private/partition_linux.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "unity.h"
#include "unity_test_runner.h"

extern char** environ;

namespace {

// Child-process protocol. The parent sets these; `app_main` runs a phase and
// exits instead of starting Unity.
constexpr char kPhaseEnv[] = "ESP_IDF_STABILITY_PHASE";
constexpr char kImageEnv[] = "ESP_IDF_STABILITY_IMAGE";
constexpr char kNoConfigEnv[] = "ESP_IDF_STABILITY_NO_CONFIG";

constexpr char kNamespace[] = "stability";
constexpr char kKey[] = "value";
constexpr std::uint32_t kStoredValue = 0x5A5AA5A5U;

// Child exit codes.
constexpr int kOk = 0;
constexpr int kWrongValue = 1;
constexpr int kAbsent = 2;
constexpr int kSetupFailed = 3;
constexpr int kUnknownPhase = 4;

// The partition table is a packed array of 32-byte records. Its header lives
// in `bootloader_support`, which has no `linux` implementation, so the fields
// this suite needs are mirrored here. Only `magic`, `offset` and `size` are
// read; `type`, `subtype`, `label` and `flags` keep the layout complete.
struct PartitionEntry {
    std::uint16_t magic;
    std::uint8_t type;
    std::uint8_t subtype;
    std::uint32_t offset;
    std::uint32_t size;
    char label[16];
    std::uint32_t flags;
} __attribute__((packed));

static_assert(sizeof(PartitionEntry) == 32,
              "esp_partition_info_t is a 32-byte on-flash record");

constexpr std::uint16_t kEntryMagic = 0x50AA;
constexpr std::size_t kMaxPartitionTableBytes = 0x1000;
constexpr std::uint32_t kMinimumFlashSize = 0x10000;

struct FlashLayout {
    std::array<std::uint8_t, kMaxPartitionTableBytes> table{};
    std::size_t table_size = 0;
    std::uint32_t flash_size = 0;
};

// Reads the generated partition table and computes the flash size that holds
// it. The size mirrors what `esp_partition_file_mmap()` derives when it
// creates a temporary flash file: the highest partition end (or the end of
// the table) rounded up to the emulated sector size.
bool load_layout(FlashLayout& layout)
{
    std::FILE* file = std::fopen(ESP_IDF_STABILITY_PARTITION_TABLE, "rb");
    if (file == nullptr) {
        return false;
    }
    layout.table_size =
        std::fread(layout.table.data(), 1, layout.table.size(), file);
    const bool read_ok = std::ferror(file) == 0;
    std::fclose(file);
    if (!read_ok || layout.table_size < sizeof(PartitionEntry)) {
        return false;
    }

    std::uint64_t end = 0;
    for (std::size_t position = 0;
         position + sizeof(PartitionEntry) <= layout.table_size;
         position += sizeof(PartitionEntry)) {
        PartitionEntry entry{};
        std::memcpy(&entry, layout.table.data() + position, sizeof(entry));
        if (entry.magic != kEntryMagic) {
            break;
        }
        const std::uint64_t entry_end =
            static_cast<std::uint64_t>(entry.offset) + entry.size;
        if (entry_end > end) {
            end = entry_end;
        }
    }

    const std::uint64_t table_end =
        static_cast<std::uint64_t>(CONFIG_PARTITION_TABLE_OFFSET) +
        layout.table_size;
    std::uint64_t required = end > table_end ? end : table_end;
    const std::uint64_t sector = ESP_PARTITION_EMULATED_SECTOR_SIZE;
    required = ((required + sector - 1) / sector) * sector;
    if (required < kMinimumFlashSize) {
        required = kMinimumFlashSize;
    }
    layout.flash_size = static_cast<std::uint32_t>(required);
    return true;
}

bool create_flash_image(char const* path)
{
    FlashLayout layout;
    if (!load_layout(layout)) {
        return false;
    }

    const int descriptor = ::open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (descriptor < 0) {
        return false;
    }

    bool ok =
        ::ftruncate(descriptor, static_cast<off_t>(layout.flash_size)) == 0;
    std::array<std::uint8_t, 4096> erased{};
    erased.fill(std::uint8_t{0xFF});
    for (std::uint32_t offset = 0; ok && offset < layout.flash_size;) {
        const std::uint32_t remaining = layout.flash_size - offset;
        const std::size_t chunk =
            remaining < erased.size() ? remaining : erased.size();
        const ssize_t written = ::pwrite(descriptor, erased.data(), chunk,
                                         static_cast<off_t>(offset));
        if (written <= 0) {
            ok = false;
            break;
        }
        offset += static_cast<std::uint32_t>(written);
    }

    if (ok) {
        const ssize_t written =
            ::pwrite(descriptor, layout.table.data(), layout.table_size,
                     static_cast<off_t>(CONFIG_PARTITION_TABLE_OFFSET));
        ok = written == static_cast<ssize_t>(layout.table_size);
    }
    if (::close(descriptor) != 0) {
        ok = false;
    }
    if (!ok) {
        ::unlink(path);
    }
    return ok;
}

// Installs the private hook: every later partition operation in this process
// uses `image` instead of creating a temporary file.
void configure_flash_file(char const* image)
{
    esp_partition_file_mmap_ctrl_t* control =
        esp_partition_get_file_mmap_ctrl_input();
    std::memset(control, 0, sizeof(*control));
    std::snprintf(control->flash_file_name, sizeof(control->flash_file_name),
                  "%s", image);
    // A named file must not also carry a size or a partition table: ESP-IDF
    // rejects that combination because the file already describes the flash.
    control->flash_file_size = 0;
    control->partition_file_name[0] = '\0';
    control->remove_dump = false;
}

[[noreturn]] void run_write(bool kill_after_commit)
{
    if (nvs_flash_init() != ESP_OK) {
        _exit(kSetupFailed);
    }

    nvs_handle_t handle = 0;
    if (nvs_open(kNamespace, NVS_READWRITE, &handle) != ESP_OK) {
        _exit(kSetupFailed);
    }
    if (nvs_set_u32(handle, kKey, kStoredValue) != ESP_OK) {
        _exit(kSetupFailed);
    }
    if (nvs_commit(handle) != ESP_OK) {
        _exit(kSetupFailed);
    }
    nvs_close(handle);

    if (kill_after_commit) {
        // No shutdown and no flush: the file is MAP_SHARED, so a committed
        // write must already be visible to the next process in the page cache.
        ::raise(SIGKILL);
    }
    _exit(kOk);
}

[[noreturn]] void run_read()
{
    if (nvs_flash_init() != ESP_OK) {
        _exit(kSetupFailed);
    }

    nvs_handle_t handle = 0;
    const esp_err_t opened = nvs_open(kNamespace, NVS_READONLY, &handle);
    if (opened == ESP_ERR_NVS_NOT_FOUND) {
        _exit(kAbsent);
    }
    if (opened != ESP_OK) {
        _exit(kSetupFailed);
    }

    std::uint32_t value = 0;
    const esp_err_t read = nvs_get_u32(handle, kKey, &value);
    nvs_close(handle);
    if (read == ESP_ERR_NVS_NOT_FOUND) {
        _exit(kAbsent);
    }
    if (read != ESP_OK) {
        _exit(kSetupFailed);
    }
    _exit(value == kStoredValue ? kOk : kWrongValue);
}

[[noreturn]] void run_phase(char const* phase)
{
    char const* const image = std::getenv(kImageEnv);
    char const* const no_config = std::getenv(kNoConfigEnv);
    const bool use_file =
        no_config == nullptr || std::strcmp(no_config, "1") != 0;
    if (use_file) {
        if (image == nullptr || image[0] == '\0') {
            _exit(kSetupFailed);
        }
        configure_flash_file(image);
    }

    if (std::strcmp(phase, "write") == 0) {
        run_write(false);
    }
    if (std::strcmp(phase, "write-kill") == 0) {
        run_write(true);
    }
    if (std::strcmp(phase, "read") == 0) {
        run_read();
    }
    _exit(kUnknownPhase);
}

enum class ChildOutcome : std::uint8_t {
    kNotStarted,
    kExited,
    kSignaled,
};

struct ChildResult {
    ChildOutcome outcome = ChildOutcome::kNotStarted;
    int code = -1;
};

// Runs this ELF in a child phase. `posix_spawn` is used rather than `fork` so
// the child is a fresh process image with a fresh mapping of the flash file.
ChildResult spawn_phase(char const* phase, char const* image, bool use_file)
{
    ChildResult result;

    char self[4096];
    const ssize_t length = ::readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (length <= 0 || static_cast<std::size_t>(length) >= sizeof(self)) {
        return result;
    }
    self[length] = '\0';

    if (::setenv(kPhaseEnv, phase, 1) != 0) {
        return result;
    }
    if (image != nullptr) {
        if (::setenv(kImageEnv, image, 1) != 0) {
            return result;
        }
    } else {
        ::unsetenv(kImageEnv);
    }
    if (::setenv(kNoConfigEnv, use_file ? "0" : "1", 1) != 0) {
        return result;
    }

    char* argv[] = {self, nullptr};
    pid_t child = 0;
    const int spawned =
        ::posix_spawn(&child, self, nullptr, nullptr, argv, environ);

    ::unsetenv(kPhaseEnv);
    ::unsetenv(kImageEnv);
    ::unsetenv(kNoConfigEnv);
    if (spawned != 0) {
        return result;
    }

    int status = 0;
    while (::waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            return result;
        }
    }

    if (WIFSIGNALED(status)) {
        result.outcome = ChildOutcome::kSignaled;
        result.code = WTERMSIG(status);
    } else if (WIFEXITED(status)) {
        result.outcome = ChildOutcome::kExited;
        result.code = WEXITSTATUS(status);
    }
    return result;
}

// A temporary directory holding one flash image for a test case.
class TempImage {
  public:
    TempImage()
    {
        char pattern[] = "/tmp/esp-idf-stability-XXXXXX";
        char* directory = ::mkdtemp(pattern);
        if (directory == nullptr) {
            return;
        }
        directory_ = directory;
        path_ = directory_ + "/flash.bin";
    }

    TempImage(const TempImage&) = delete;
    TempImage& operator=(const TempImage&) = delete;

    ~TempImage()
    {
        if (!path_.empty()) {
            ::unlink(path_.c_str());
        }
        if (!directory_.empty()) {
            ::rmdir(directory_.c_str());
        }
    }

    bool valid() const { return !path_.empty(); }

    char const* path() const { return path_.c_str(); }

  private:
    std::string directory_;
    std::string path_;
};

void assert_exited(ChildResult const& result, int expected)
{
    TEST_ASSERT_TRUE_MESSAGE(result.outcome == ChildOutcome::kExited,
                             "child did not exit normally");
    TEST_ASSERT_EQUAL_INT(expected, result.code);
}

}  // namespace

// Unity requires these, even when empty.
void setUp(void) {}

void tearDown(void) {}

TEST_CASE("esp-idf stability: NVS persists across separate processes",
          "[esp-idf-stability]")
{
    TempImage image;
    TEST_ASSERT_TRUE_MESSAGE(image.valid(), "mkdtemp failed");
    TEST_ASSERT_TRUE_MESSAGE(create_flash_image(image.path()),
                             "could not create the emulated flash image");

    assert_exited(spawn_phase("write", image.path(), true), kOk);
    assert_exited(spawn_phase("read", image.path(), true), kOk);
}

TEST_CASE("esp-idf stability: committed NVS survives a killed writer",
          "[esp-idf-stability]")
{
    TempImage image;
    TEST_ASSERT_TRUE_MESSAGE(image.valid(), "mkdtemp failed");
    TEST_ASSERT_TRUE_MESSAGE(create_flash_image(image.path()),
                             "could not create the emulated flash image");

    const ChildResult writer = spawn_phase("write-kill", image.path(), true);
    TEST_ASSERT_TRUE_MESSAGE(writer.outcome == ChildOutcome::kSignaled,
                             "writer was not killed");
    TEST_ASSERT_EQUAL_INT(SIGKILL, writer.code);

    assert_exited(spawn_phase("read", image.path(), true), kOk);
}

TEST_CASE("esp-idf stability: without a flash file processes do not share NVS",
          "[esp-idf-stability]")
{
    // The control: the default emulation creates a fresh temporary per
    // process, so the reader must not see the writer's namespace. This keeps
    // the persistence cases from passing for an unrelated reason.
    assert_exited(spawn_phase("write", nullptr, false), kOk);
    assert_exited(spawn_phase("read", nullptr, false), kAbsent);
}

extern "C" void app_main(void)
{
    if (char const* const phase = std::getenv(kPhaseEnv)) {
        run_phase(phase);
    }

    unity_run_all_tests();
    std::exit(Unity.TestFailures == 0 ? EXIT_SUCCESS : EXIT_FAILURE);
}
