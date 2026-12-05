// Persistent emulated flash for donny.
//
// The ESP-IDF `linux` target creates a fresh temporary flash file per process,
// so NVS is empty on every launch. Naming a real file through the private
// `esp_partition_get_file_mmap_ctrl_input()` hook makes the whole emulated
// flash survive: NVS is only the part donny writes, and the image is
// `MAP_SHARED`, so a committed write is visible to the next process even when
// the writer is killed.
//
// The file must already be a full flash image: when a file name is set,
// ESP-IDF does not copy in the partition table. The first run therefore creates
// it from the generated table, and later runs refuse an image whose table no
// longer matches the build.
#include "flash_image.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#include "esp_private/partition_linux.h"
#include "sdkconfig.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace thermo::simulator {
namespace {

constexpr char kTag[] = "donny_flash";
constexpr char kFlashFileEnv[] = "DONNY_FLASH_FILE";
constexpr std::uint16_t kEntryMagic = 0x50AA;
constexpr std::size_t kMaxPartitionTableBytes = 0x1000;
constexpr std::uint32_t kMinimumFlashSize = 0x10000;

// `esp_partition_info_t` lives in `bootloader_support`, which has no `linux`
// build. Only `magic`, `offset` and `size` are read; the remaining fields keep
// the 32-byte on-flash layout complete.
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

struct FlashLayout {
    std::array<std::uint8_t, kMaxPartitionTableBytes> table{};
    std::size_t table_size = 0;
    std::uint32_t flash_size = 0;
};

// Mirrors the size `esp_partition_file_mmap()` derives for a temporary image:
// the highest partition end (or the end of the table) rounded up to the
// emulated sector size.
[[nodiscard]] bool load_layout(FlashLayout& layout) noexcept
{
    std::FILE* file = std::fopen(DONNY_PARTITION_TABLE, "rb");
    if (file == nullptr) {
        ESP_LOGE(kTag, "cannot open %s", DONNY_PARTITION_TABLE);
        return false;
    }
    layout.table_size =
        std::fread(layout.table.data(), 1, layout.table.size(), file);
    const bool read_ok = std::ferror(file) == 0;
    std::fclose(file);
    if (!read_ok || layout.table_size < sizeof(PartitionEntry)) {
        ESP_LOGE(kTag, "cannot read %s", DONNY_PARTITION_TABLE);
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

[[nodiscard]] bool create_flash_image(char const* path,
                                      FlashLayout const& layout) noexcept
{
    const int descriptor = ::open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (descriptor < 0) {
        ESP_LOGE(kTag, "cannot create %s: %s", path, std::strerror(errno));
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
        ESP_LOGE(kTag, "cannot write %s", path);
        ::unlink(path);
    }
    return ok;
}

// A pre-existing image is only usable when it carries this build's partition
// table: NVS resolves its partition from that table, and a stale layout would
// write into the wrong region.
[[nodiscard]] bool image_matches(char const* path,
                                 FlashLayout const& layout) noexcept
{
    const int descriptor = ::open(path, O_RDONLY);
    if (descriptor < 0) {
        ESP_LOGE(kTag, "cannot open %s: %s", path, std::strerror(errno));
        return false;
    }

    std::array<std::uint8_t, kMaxPartitionTableBytes> table{};
    const ssize_t count =
        ::pread(descriptor, table.data(), layout.table_size,
                static_cast<off_t>(CONFIG_PARTITION_TABLE_OFFSET));
    ::close(descriptor);
    if (count != static_cast<ssize_t>(layout.table_size) ||
        std::memcmp(table.data(), layout.table.data(), layout.table_size) !=
            0) {
        ESP_LOGE(kTag,
                 "%s has a different partition table; delete it to "
                 "start with a fresh NVS",
                 path);
        return false;
    }
    return true;
}

[[nodiscard]] char const* selected_path() noexcept
{
    char const* const override = std::getenv(kFlashFileEnv);
    if (override != nullptr && override[0] != '\0') {
        return override;
    }
    return DONNY_FLASH_FILE;
}

}  // namespace

bool install_persistent_flash() noexcept
{
    char const* const path = selected_path();
    FlashLayout layout;
    if (!load_layout(layout)) {
        return false;
    }

    struct stat info{};
    if (::stat(path, &info) == 0) {
        if (!S_ISREG(info.st_mode)) {
            ESP_LOGE(kTag, "%s is not a regular file", path);
            return false;
        }
        if (!image_matches(path, layout)) {
            return false;
        }
        ESP_LOGI(kTag, "using existing flash image %s", path);
    } else if (errno == ENOENT) {
        if (!create_flash_image(path, layout)) {
            return false;
        }
        ESP_LOGI(kTag, "created flash image %s", path);
    } else {
        ESP_LOGE(kTag, "cannot inspect %s: %s", path, std::strerror(errno));
        return false;
    }

    esp_partition_file_mmap_ctrl_t* const control =
        esp_partition_get_file_mmap_ctrl_input();
    std::memset(control, 0, sizeof(*control));
    const int written = std::snprintf(
        control->flash_file_name, sizeof(control->flash_file_name), "%s", path);
    if (written < 0 ||
        static_cast<std::size_t>(written) >= sizeof(control->flash_file_name)) {
        ESP_LOGE(kTag, "flash image path is too long: %s", path);
        return false;
    }
    // A named file must not also carry a size or a partition table: ESP-IDF
    // rejects that combination because the file already describes the flash.
    control->flash_file_size = 0;
    control->partition_file_name[0] = '\0';
    control->remove_dump = false;
    return true;
}

}  // namespace thermo::simulator
