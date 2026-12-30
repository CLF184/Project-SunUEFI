// SPDX-License-Identifier: BSD-2-Clause-Patent
/* Build one AuxOsBoot EFI from an AuxiliaryOS release APK or Android boot v0
 * image. An APK contains a self-contained AArch64 UEFI kernel PE and is written
 * directly as AuxOsBoot.efi; a legacy boot image is wrapped for the raw loader.
 * The same conversion is available on the PC through tools/build_auxos_efi.py.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <sha2.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

size_t ZSTD_decompress(void *dst, size_t dst_capacity, const void *src, size_t src_size);
unsigned long long ZSTD_getFrameContentSize(const void *src, size_t src_size);
unsigned ZSTD_isError(size_t result);

#define PAGE 2048u
#define AUX_HEADER 4096u
#define AUX_ALIGN 4096u
#define AUX_VERSION 2u
#define MAX_KERNEL (64u * 1024u * 1024u)
#define MAX_DTB 0x1F0000u
#define MAX_RAMDISK (16u * 1024u * 1024u)
#define MAX_ZSTD (64u * 1024u * 1024u)
#define AUX_CMDLINE_BYTES 1536u
#define AUX_EXTRA_CMDLINE_BYTES 512u
#define AUX_MAX_CMDLINE (AUX_CMDLINE_BYTES + AUX_EXTRA_CMDLINE_BYTES - 2u)
#define AUX_CMDLINE_BUFFER_BYTES (AUX_MAX_CMDLINE + 1u)

struct blob { unsigned char *data; size_t size; };

static void fail(const char *message) {
  fprintf(stderr, "piano-auxos-efi: %s\n", message);
  exit(1);
}
static void require(int ok, const char *message) { if (!ok) fail(message); }

static uint32_t le32(const unsigned char *p) {
  return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint16_t le16(const unsigned char *p) { return (uint16_t)(p[0] | (uint16_t)p[1] << 8); }
static uint64_t le64(const unsigned char *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static uint32_t be32(const unsigned char *p) {
  return p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24;
}
static void put32(unsigned char *p, uint32_t v) {
  p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
  p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}
static void put64(unsigned char *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }

static size_t align(size_t value, size_t alignment) {
  return (value + alignment - 1) / alignment * alignment;
}

static struct blob read_file(const char *path) {
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  require(fd >= 0, "cannot open input");
  struct stat st;
  require(fstat(fd, &st) == 0 && st.st_size > 0 && (uint64_t)st.st_size < (uint64_t)1 << 34, "invalid input size");
  struct blob blob;
  blob.size = (size_t)st.st_size;
  blob.data = malloc(blob.size);
  require(blob.data != NULL, "out of memory");
  size_t done = 0;
  while (done < blob.size) {
    ssize_t got = read(fd, blob.data + done, blob.size - done);
    if (got < 0 && errno == EINTR) continue;
    require(got > 0, "short read");
    done += (size_t)got;
  }
  close(fd);
  return blob;
}

static void write_file(const char *path, const unsigned char *data, size_t size) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  require(fd >= 0, "cannot create output");
  size_t done = 0;
  while (done < size) {
    ssize_t wrote = write(fd, data + done, size - done);
    if (wrote < 0 && errno == EINTR) continue;
    require(wrote > 0, "short write");
    done += (size_t)wrote;
  }
  require(fsync(fd) == 0, "output sync failed");
  require(close(fd) == 0, "output close failed");
}

static void sha256(unsigned char out[32], const unsigned char *data, size_t size) {
  SHA2_CTX context;
  SHA256Init(&context);
  SHA256Update(&context, data, size);
  SHA256Final(out, &context);
}

static void sha256_hex(char out[65], const unsigned char *data, size_t size) {
  unsigned char digest[32];
  sha256(digest, data, size);
  for (size_t i = 0; i < sizeof(digest); ++i) snprintf(out + i * 2, 3, "%02x", digest[i]);
  out[64] = 0;
}

static struct blob gunzip(const unsigned char *source, size_t source_bytes, size_t *consumed) {
  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  require(inflateInit2(&stream, 15 + 16) == Z_OK, "gzip init failed");
  size_t capacity = source_bytes * 4u + 0x100000u;
  if (capacity > MAX_KERNEL) capacity = MAX_KERNEL;
  unsigned char *output = malloc(capacity);
  require(output != NULL, "out of memory");
  stream.next_in = (Bytef *)source;
  stream.avail_in = (uInt)source_bytes;
  stream.next_out = output;
  stream.avail_out = (uInt)capacity;
  int result = inflate(&stream, Z_FINISH);
  if (result != Z_STREAM_END) {
    inflateEnd(&stream);
    free(output);
    fail("gzip kernel is incomplete or exceeds the kernel limit");
  }
  *consumed = (size_t)stream.total_in;
  size_t bytes = (size_t)stream.total_out;
  inflateEnd(&stream);
  struct blob blob = {output, bytes};
  return blob;
}

static struct blob inflate_raw(const unsigned char *source, size_t source_bytes, size_t output_size) {
  require(source_bytes <= UINT32_MAX && output_size <= UINT32_MAX, "deflate entry is too large");
  z_stream stream;
  memset(&stream, 0, sizeof(stream));
  require(inflateInit2(&stream, -15) == Z_OK, "raw deflate init failed");
  unsigned char *output = malloc(output_size ? output_size : 1);
  if (!output) {
    inflateEnd(&stream);
    fail("out of memory");
  }
  stream.next_in = (Bytef *)source;
  stream.avail_in = (uInt)source_bytes;
  stream.next_out = output;
  stream.avail_out = (uInt)output_size;
  int result = inflate(&stream, Z_FINISH);
  size_t produced = (size_t)stream.total_out;
  inflateEnd(&stream);
  if (result != Z_STREAM_END || produced != output_size) {
    free(output);
    fail("deflate entry is incomplete or has the wrong size");
  }
  struct blob blob = {output, produced};
  return blob;
}

static struct blob unzstd(const unsigned char *source, size_t source_bytes) {
  unsigned long long size = ZSTD_getFrameContentSize(source, source_bytes);
  require(size != UINT64_MAX && size != UINT64_MAX - 1 && size > 0 && size <= MAX_KERNEL,
          "zstd kernel has an invalid decompressed size");
  unsigned char *output = malloc((size_t)size);
  require(output != NULL, "out of memory");
  size_t result = ZSTD_decompress(output, (size_t)size, source, source_bytes);
  if (ZSTD_isError(result) || result != (size_t)size) {
    free(output);
    fail("zstd kernel cannot be decompressed");
  }
  struct blob blob = {output, result};
  return blob;
}

static struct blob zip_read_member(const struct blob *zip, const char *name) {
  size_t name_size = strlen(name);
  require(zip->size >= 22 && zip->size <= UINT32_MAX, "APK is not a valid ZIP archive");
  size_t search_min = zip->size > 22 + 65535 ? zip->size - 22 - 65535 : 0;
  size_t eocd = SIZE_MAX;
  for (size_t pos = zip->size - 22;; --pos) {
    if (!memcmp(zip->data + pos, "PK\x05\x06", 4) &&
        pos + 22 + le16(zip->data + pos + 20) == zip->size) {
      eocd = pos;
      break;
    }
    if (pos == search_min) break;
  }
  require(eocd != SIZE_MAX && eocd + 22 <= zip->size, "APK is not a valid ZIP archive");
  require(le16(zip->data + eocd + 4) == 0 && le16(zip->data + eocd + 6) == 0,
          "multi-disk APK archives are unsupported");
  require(le16(zip->data + eocd + 8) == le16(zip->data + eocd + 10),
          "incomplete APK central directory is unsupported");
  unsigned entries = le16(zip->data + eocd + 10);
  uint32_t directory_size = le32(zip->data + eocd + 12);
  uint32_t directory = le32(zip->data + eocd + 16);
  require(entries > 0 && entries != 0xffffu && directory_size != UINT32_MAX && directory != UINT32_MAX &&
              (size_t)directory + directory_size <= eocd,
          "ZIP64 or truncated APK archives are unsupported");
  size_t pos = directory;
  for (unsigned index = 0; index < entries; ++index) {
    require(pos + 46 <= zip->size && !memcmp(zip->data + pos, "PK\x01\x02", 4),
            "APK central directory is invalid");
    uint16_t flags = le16(zip->data + pos + 8);
    uint16_t method = le16(zip->data + pos + 10);
    uint32_t compressed = le32(zip->data + pos + 20);
    uint32_t uncompressed = le32(zip->data + pos + 24);
    uint16_t filename_size = le16(zip->data + pos + 28);
    uint16_t extra_size = le16(zip->data + pos + 30);
    uint16_t comment_size = le16(zip->data + pos + 32);
    uint32_t local = le32(zip->data + pos + 42);
    size_t next = pos + 46 + filename_size + extra_size + comment_size;
    require(next <= zip->size, "APK central directory entry is truncated");
    if (filename_size == name_size && !memcmp(zip->data + pos + 46, name, name_size)) {
      require(!(flags & 1), "encrypted APK entries are unsupported");
      require(compressed != UINT32_MAX && uncompressed != UINT32_MAX && local + 30 <= zip->size &&
                  !memcmp(zip->data + local, "PK\x03\x04", 4),
              "APK local entry is invalid");
      uint16_t local_name = le16(zip->data + local + 26);
      uint16_t local_extra = le16(zip->data + local + 28);
      size_t data_offset = (size_t)local + 30 + local_name + local_extra;
      require(data_offset <= zip->size && compressed <= zip->size - data_offset,
              "APK compressed entry exceeds archive");
      if (method == 0) {
        require(compressed == uncompressed, "stored APK entry size differs");
        unsigned char *copy = malloc(uncompressed ? uncompressed : 1);
        require(copy != NULL, "out of memory");
        memcpy(copy, zip->data + data_offset, uncompressed);
        struct blob result = {copy, uncompressed};
        return result;
      }
      require(method == 8, "APK member uses an unsupported compression method");
      return inflate_raw(zip->data + data_offset, compressed, uncompressed);
    }
    pos = next;
  }
  fail("APK is missing a required entry");
  struct blob missing = {NULL, 0};
  return missing;
}

static int manifest_digest(const struct blob *manifest, const char *name, char out[65]) {
  size_t name_size = strlen(name);
  size_t pos = 0;
  while (pos < manifest->size) {
    size_t line_end = pos;
    while (line_end < manifest->size && manifest->data[line_end] != '\n') ++line_end;
    size_t key_end = pos;
    while (key_end < line_end && !isspace(manifest->data[key_end])) ++key_end;
    size_t value = key_end;
    while (value < line_end && isspace(manifest->data[value])) ++value;
    size_t value_end = value;
    while (value_end < line_end && !isspace(manifest->data[value_end])) ++value_end;
    if (key_end - pos == name_size && !memcmp(manifest->data + pos, name, name_size)) {
      if (value_end - value != 64) return 0;
      for (size_t index = 0; index < 64; ++index) {
        unsigned char ch = manifest->data[value + index];
        if (!isxdigit(ch)) return 0;
        out[index] = (char)tolower(ch);
      }
      out[64] = 0;
      return 1;
    }
    pos = line_end < manifest->size ? line_end + 1 : manifest->size;
  }
  return 0;
}

static size_t last_section(const unsigned char *pe, size_t pe_bytes, size_t *section_offset,
                           size_t *raw_offset, size_t *raw_size, size_t *virtual_size,
                           size_t *virtual_address, size_t *size_of_image_offset,
                           size_t *section_alignment, size_t *file_alignment,
                           size_t *section_table, unsigned *section_count,
                           size_t *characteristics) {
  require(pe_bytes >= 0x40 && pe[0] == 'M' && pe[1] == 'Z', "template is not a PE image");
  size_t pe_offset = le32(pe + 0x3c);
  require(pe_offset + 24 <= pe_bytes && !memcmp(pe + pe_offset, "PE\0\0", 4), "template has no PE signature");
  size_t coff = pe_offset + 4;
  unsigned sections = (unsigned)le32(pe + coff + 2) & 0xffffu;
  size_t optional_size = (unsigned)le32(pe + coff + 16) & 0xffffu;
  size_t optional = coff + 20;
  require(sections > 0 && sections <= 96 && optional + optional_size <= pe_bytes, "unsupported PE layout");
  require((le32(pe + optional) & 0xffffu) == 0x20b, "template is not PE32+");
  size_t section_align = le32(pe + optional + 32);
  size_t file_align = le32(pe + optional + 36);
  size_t image_offset = optional + 56;
  require(section_align >= file_align && file_align >= 0x200, "invalid PE alignment");
  size_t table = optional + optional_size;
  size_t chosen = 0, chosen_end = 0, chosen_raw = 0, chosen_size = 0, chosen_vsize = 0, chosen_va = 0;
  size_t chosen_traits = 0, chosen_virtual_end = 0;
  size_t max_raw_end = 0;
  for (size_t index = 0; index < sections; ++index) {
    size_t offset = table + index * 40;
    size_t vsize = le32(pe + offset + 8);
    size_t va = le32(pe + offset + 12);
    size_t raw_size = le32(pe + offset + 16);
    size_t raw = le32(pe + offset + 20);
    size_t traits = le32(pe + offset + 36);
    require(raw + raw_size <= pe_bytes, "template section is truncated");
    if (raw + raw_size > max_raw_end) max_raw_end = raw + raw_size;
    size_t virtual_end = va + (vsize > raw_size ? vsize : raw_size);
    if (virtual_end >= chosen_virtual_end) {
      chosen = offset; chosen_end = raw + raw_size; chosen_raw = raw;
      chosen_size = raw_size; chosen_vsize = vsize; chosen_va = va;
      chosen_traits = traits; chosen_virtual_end = virtual_end;
    }
  }
  require(chosen != 0, "template has no section");
  require(chosen_end == max_raw_end, "template payload section is not the last file data");
  *section_offset = chosen;
  *raw_offset = chosen_raw;
  *raw_size = chosen_size;
  *virtual_size = chosen_vsize;
  *virtual_address = chosen_va;
  *size_of_image_offset = image_offset;
  *section_alignment = section_align;
  *file_alignment = file_align;
  *section_table = table;
  *section_count = sections;
  *characteristics = chosen_traits;
  return max_raw_end;
}

static struct blob append_payload(const struct blob *template_blob, const struct blob *payload) {
  const unsigned char *pe = template_blob->data;
  size_t bytes = template_blob->size;
  size_t section_offset, raw_offset, raw_size, virtual_size, virtual_address;
  size_t image_offset, section_align, file_align, table, characteristics;
  unsigned sections;
  size_t data_end = last_section(pe, bytes, &section_offset, &raw_offset, &raw_size,
                                 &virtual_size, &virtual_address, &image_offset,
                                 &section_align, &file_align, &table, &sections,
                                 &characteristics);
  size_t payload_offset = align(data_end, file_align);
  size_t raw_end = payload_offset + payload->size;
  size_t new_raw_size = align(raw_end - raw_offset, file_align);
  size_t new_virtual_size = raw_end - raw_offset;
  if (new_virtual_size < virtual_size) new_virtual_size = virtual_size;
  size_t total = raw_offset + new_raw_size;
  if (total < raw_end) total = raw_end;
  unsigned char *out = calloc(1, total);
  require(out != NULL, "out of memory");
  memcpy(out, pe, data_end);
  memcpy(out + payload_offset, payload->data, payload->size);
  put32(out + section_offset + 8, (uint32_t)new_virtual_size);
  put32(out + section_offset + 16, (uint32_t)new_raw_size);
  put32(out + section_offset + 36, (uint32_t)((characteristics | 0x40000000u) & ~0x02000000u));
  size_t mapped_end = 0;
  for (unsigned index = 0; index < sections; ++index) {
    size_t offset = table + index * 40;
    size_t vsize = le32(out + offset + 8);
    size_t va = le32(out + offset + 12);
    size_t raw_size = le32(out + offset + 16);
    if (offset == section_offset) {
      vsize = new_virtual_size;
      raw_size = new_raw_size;
    }
    size_t end = va + (vsize > raw_size ? vsize : raw_size);
    if (end > mapped_end) mapped_end = end;
  }
  size_t image = align(mapped_end, section_align);
  put32(out + image_offset, (uint32_t)image);
  struct blob result = {out, total};
  return result;
}

static void copy_cmdline(unsigned char *output, size_t capacity, const unsigned char *data) {
  const char *cmdline = (const char *)data + 64;
  const char *extra = (const char *)data + 608;
  char combined[AUX_CMDLINE_BUFFER_BYTES];
  snprintf(combined, sizeof(combined), "%.512s %.1024s", cmdline, extra);

  static const char disabled[] = "panic=0 reboot_timeout=0";
  size_t used = 0;
  const char *at = combined;
  while (*at) {
    while (isspace((unsigned char)*at)) ++at;
    const char *start = at;
    int quoted = 0;
    while (*at && (quoted || !isspace((unsigned char)*at))) {
      if (*at == '"') quoted = !quoted;
      ++at;
    }
    size_t length = (size_t)(at - start);
    if (!length || !strncmp(start, "panic=", 6) || !strncmp(start, "reboot_timeout=", 15) ||
        !strncmp(start, "panic_reboot_reason=", 20) || !strncmp(start, "reboot_timeout_reason=", 22)) continue;
    require(used + (used != 0) + length + 1 + sizeof(disabled) <= capacity, "command line is too long");
    if (used) output[used++] = ' ';
    memcpy(output + used, start, length);
    used += length;
  }
  // AuxOS processes options in order, including those after a quoted space.
  if (used) output[used++] = ' ';
  memcpy(output + used, disabled, sizeof(disabled));
}

static size_t append_unique_words(char *output, size_t used, size_t capacity, const char *text) {
  const char *at = text;
  while (*at) {
    while (isspace((unsigned char)*at)) ++at;
    if (!*at) break;
    const char *start = at;
    while (*at && !isspace((unsigned char)*at)) ++at;
    size_t length = (size_t)(at - start), cursor = 0;
    int found = 0;
    while (cursor < used) {
      while (cursor < used && isspace((unsigned char)output[cursor])) ++cursor;
      size_t word = cursor;
      while (cursor < used && !isspace((unsigned char)output[cursor])) ++cursor;
      if (cursor - word == length && !memcmp(output + word, start, length)) { found = 1; break; }
    }
    if (found) continue;
    require(used + (used ? 1 : 0) + length < capacity, "command line is too long");
    if (used) output[used++] = ' ';
    memcpy(output + used, start, length); used += length;
  }
  return used;
}

static void store_cmdline(unsigned char *payload, const char *cmdline, size_t length) {
  // Keep both public array terminators valid; the loader joins the two fields.
  require(length && length <= AUX_MAX_CMDLINE, "command line is too long");
  memset(payload + 264, 0, AUX_CMDLINE_BYTES + AUX_EXTRA_CMDLINE_BYTES);
  size_t first = length < AUX_CMDLINE_BYTES ? length : AUX_CMDLINE_BYTES - 1u;
  memcpy(payload + 264, cmdline, first);
  if (length > first) memcpy(payload + 1800, cmdline + first, length - first);
}

static void validate_efi_image(const struct blob *kernel) {
  require(kernel->size >= 4096 && kernel->data[0] == 'M' && kernel->data[1] == 'Z',
          "APK kernel is not a UEFI PE image");
  uint32_t pe = le32(kernel->data + 0x3c);
  require((size_t)pe + 94 <= kernel->size && !memcmp(kernel->data + pe, "PE\0\0", 4),
          "APK kernel has no valid PE header");
  require(le16(kernel->data + pe + 4) == 0xaa64 && le16(kernel->data + pe + 24) == 0x20b &&
              le16(kernel->data + pe + 24 + 68) == 10,
          "APK kernel is not an AArch64 UEFI application");
}

static struct blob load_apk_kernel(const struct blob *apk) {
  struct blob manifest = zip_read_member(apk, "assets/asset-manifest.txt");
  struct blob kernel_zst = zip_read_member(apk, "assets/builtin/kernel.zst");
  char expected_zst[65], expected_kernel[65], actual[65];
  require(manifest_digest(&manifest, "builtin/kernel.zst", expected_zst),
          "APK asset manifest is missing builtin/kernel.zst");
  require(manifest_digest(&manifest, "builtin/kernel", expected_kernel),
          "APK asset manifest is missing builtin/kernel");
  free(manifest.data);
  sha256_hex(actual, kernel_zst.data, kernel_zst.size);
  require(!strcmp(actual, expected_zst), "APK kernel.zst does not match its asset manifest");
  struct blob kernel = unzstd(kernel_zst.data, kernel_zst.size);
  free(kernel_zst.data);
  sha256_hex(actual, kernel.data, kernel.size);
  require(!strcmp(actual, expected_kernel), "decompressed APK kernel does not match its asset manifest");
  validate_efi_image(&kernel);
  return kernel;
}

static struct blob pack_parts(const struct blob *image, struct blob kernel,
    const unsigned char *ramdisk, size_t ramdisk_size, const unsigned char *dtb, size_t dtb_size,
    const char *cmdline) {
  const unsigned char *data = image->data;
  require(dtb_size >= 40 && dtb_size <= MAX_DTB && be32(dtb) == 0xd00dfeed &&
          be32(dtb+4) == dtb_size, "invalid DTB");
  require(kernel.size >= 64 && (!memcmp(kernel.data + 56, "ARM\x64", 4) || !memcmp(kernel.data + 56, "ARMd", 4)),
          "kernel is not an AArch64 Image");
  uint64_t kernel_offset = le64(kernel.data + 8), kernel_span = le64(kernel.data + 16);
  require(kernel_offset % 4096 == 0 && kernel_span >= kernel.size && kernel_span <= 0x10000000u,
          "unsupported kernel placement");
  size_t ramdisk_offset = align(AUX_HEADER + kernel.size, AUX_ALIGN);
  size_t dtb_offset = align(ramdisk_offset + ramdisk_size, AUX_ALIGN);
  size_t total = dtb_offset + dtb_size;
  unsigned char *payload = calloc(1, total);
  require(payload != NULL, "out of memory");
  memcpy(payload, "SUNUEFI-AUXv1", 13);
  put32(payload + 16, AUX_VERSION);
  put32(payload + 20, AUX_HEADER);
  put64(payload + 24, kernel.size);
  put64(payload + 32, kernel.size);
  put64(payload + 40, ramdisk_offset);
  put64(payload + 48, ramdisk_size);
  put64(payload + 56, dtb_offset);
  put64(payload + 64, dtb_size);
  put64(payload + 72, kernel_offset);
  put64(payload + 80, kernel_span);
  put32(payload + 88, cmdline ? 0 : le32(data + 12));
  put32(payload + 92, cmdline ? 0 : le32(data + 20));
  put32(payload + 96, cmdline ? 0 : le32(data + 32));
  put32(payload + 100, PAGE);
  unsigned char hash[32];
  sha256(hash, kernel.data, kernel.size); memcpy(payload + 104, hash, 32);
  sha256(hash, kernel.data, kernel.size); memcpy(payload + 136, hash, 32);
  sha256(hash, ramdisk, ramdisk_size); memcpy(payload + 168, hash, 32);
  sha256(hash, dtb, dtb_size); memcpy(payload + 200, hash, 32);
  sha256(hash, data, image->size); memcpy(payload + 232, hash, 32);
  if (cmdline) {
    store_cmdline(payload, cmdline, strlen(cmdline));
  } else copy_cmdline(payload + 264, 1536, data);
  memcpy(payload + AUX_HEADER, kernel.data, kernel.size);
  memcpy(payload + ramdisk_offset, ramdisk, ramdisk_size);
  memcpy(payload + dtb_offset, dtb, dtb_size);
  free(kernel.data);
  struct blob result = {payload, total};
  return result;
}

static struct blob make_boot_payload(const struct blob *image) {
  const unsigned char *data = image->data;
  require(image->size >= 2048 && !memcmp(data, "ANDROID!", 8), "source is not an Android boot image");
  uint32_t kernel_size = le32(data + 8);
  uint32_t ramdisk_size = le32(data + 16);
  uint32_t second_size = le32(data + 24);
  uint32_t page = le32(data + 36);
  uint32_t version = le32(data + 40);
  require(version == 0 && second_size == 0 && page == PAGE, "only Android boot v0 page 2048 is supported");
  require(kernel_size > 0 && kernel_size <= MAX_KERNEL && kernel_size <= image->size - page, "kernel exceeds source");
  size_t ramdisk_start = align((size_t)page + kernel_size, page);
  require(ramdisk_size <= MAX_RAMDISK && ramdisk_start + ramdisk_size <= image->size,
          "ramdisk exceeds source");
  size_t consumed = 0;
  struct blob kernel = gunzip(data + page, kernel_size, &consumed);
  require(consumed <= kernel_size, "gzip consumed more than the kernel area");
  size_t dtb_offset_in_source = page + consumed;
  size_t dtb_size = kernel_size - consumed;
  require(dtb_size >= 40 && dtb_size <= MAX_DTB, "DTB size is invalid");
  const unsigned char *dtb = data + dtb_offset_in_source;
  require(be32(dtb) == 0xd00dfeed && be32(dtb + 4) == dtb_size, "appended DTB is invalid");
  const unsigned char *ramdisk = data + ramdisk_start;
  if (!ramdisk_size) {
    char args[AUX_CMDLINE_BUFFER_BYTES];
    snprintf(args, sizeof(args), "%.512s%s%.1024s", (const char *)data + 64,
             data[608] ? " " : "", (const char *)data + 608);
    return pack_parts(image, kernel, ramdisk, 0, dtb, dtb_size, args);
  }
  require(ramdisk_size >= 6 && (!memcmp(ramdisk, "070701", 6) || !memcmp(ramdisk, "070702", 6)),
          "ramdisk is not a cpio archive");
  return pack_parts(image, kernel, ramdisk, ramdisk_size, dtb, dtb_size, NULL);
}

static struct blob apk_payload(const struct blob *image, const char *path, const char *cmdline) {
  // The APK kernel has a built-in initramfs. Supply only a newc trailer to the full loader.
  unsigned char initrd[124] = {0};
  memset(initrd, '0', 110);
  memcpy(initrd, "070701", 6);
  initrd[45] = '1';
  initrd[101] = 'b';
  memcpy(initrd + 110, "TRAILER!!!", 10);
  struct blob dtb = read_file(path);
  struct blob result = pack_parts(image, load_apk_kernel(image), initrd, sizeof(initrd),
                                  dtb.data, dtb.size, cmdline);
  free(dtb.data);
  return result;
}

int main(int argc, char **argv) {
  if ((argc != 5 && argc != 7) || strcmp(argv[1], "generate")) {
    fprintf(stderr, "usage: piano-auxos-efi generate SOURCE TEMPLATE OUTPUT [DTB CMDLINE | --extra-cmdline TEXT]\n");
    return 2;
  }
  struct blob image = read_file(argv[2]);
  int single_file = image.size >= 4 && !memcmp(image.data, "PK\x03\x04", 4);
  int extra_cmdline = argc == 7 && !strcmp(argv[5], "--extra-cmdline");
  require(argc == 5 || (single_file ? !extra_cmdline : extra_cmdline),
          "use DTB CMDLINE for APK or --extra-cmdline for a boot image");
  if (single_file && argc == 5) {
    struct blob kernel = load_apk_kernel(&image);
    write_file(argv[4], kernel.data, kernel.size);
    unsigned char digest[32];
    sha256(digest, kernel.data, kernel.size);
    char hex[65];
    for (size_t i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    printf("{\"output\":\"%s\",\"bytes\":%zu,\"sha256\":\"%s\",\"payload_bytes\":%zu,"
           "\"source_kind\":\"apk\",\"single_file\":true,\"direct_efi\":true}\n",
           argv[4], kernel.size, hex, kernel.size);
    free(image.data); free(kernel.data);
    return 0;
  }
  struct blob template_blob = read_file(argv[3]);
  struct blob payload;
  if (single_file) {
    payload = apk_payload(&image, argv[5], argv[6]);
  } else {
    payload = make_boot_payload(&image);
  }
  if (extra_cmdline) {
    require(payload.size >= AUX_HEADER &&
            strnlen((const char *)payload.data + 264, 1536) < 1536,
            "invalid base command line");
    char merged[AUX_CMDLINE_BUFFER_BYTES];
    size_t used = append_unique_words(merged, 0, sizeof(merged),
      (const char *)payload.data + 264);
    used = append_unique_words(merged, used, sizeof(merged), argv[6]);
    store_cmdline(payload.data, merged, used);
  }
  struct blob output = append_payload(&template_blob, &payload);
  unsigned char digest[32];
  sha256(digest, output.data, output.size);
  char hex[65];
  for (size_t i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  write_file(argv[4], output.data, output.size);
  printf("{\"output\":\"%s\",\"bytes\":%zu,\"sha256\":\"%s\",\"payload_bytes\":%zu,"
         "\"source_kind\":\"%s\",\"single_file\":false,\"direct_efi\":false}\n",
         argv[4], output.size, hex, payload.size, single_file ? "apk" : "boot-v0");
  free(image.data); free(template_blob.data); free(payload.data); free(output.data);
  return 0;
}
