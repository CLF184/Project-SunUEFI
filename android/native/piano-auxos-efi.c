// SPDX-License-Identifier: BSD-2-Clause-Patent
/* Convert an AuxiliaryOS Android boot v0 image into one AuxOsBoot EFI.
 * The EFI contains the uncompressed kernel, initrd and DTB; no other file is
 * read at boot. The same conversion is available on the PC through
 * tools/build_auxos_efi.py.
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

#define PAGE 2048u
#define AUX_HEADER 4096u
#define AUX_ALIGN 4096u
#define AUX_VERSION 2u
#define MAX_KERNEL (64u * 1024u * 1024u)
#define MAX_DTB 0x1F0000u
#define MAX_RAMDISK (16u * 1024u * 1024u)

struct blob { unsigned char *data; size_t size; };

static void fail(const char *message) {
  fprintf(stderr, "piano-auxos-efi: %s\n", message);
  exit(1);
}
static void require(int ok, const char *message) { if (!ok) fail(message); }

static uint32_t le32(const unsigned char *p) {
  return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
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
  char combined[512 + 1 + 1024 + 1];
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

static struct blob make_payload(const struct blob *image) {
  const unsigned char *data = image->data;
  require(image->size >= 2048 && !memcmp(data, "ANDROID!", 8), "source is not an Android boot image");
  uint32_t kernel_size = le32(data + 8), kernel_addr = le32(data + 12);
  uint32_t ramdisk_size = le32(data + 16), ramdisk_addr = le32(data + 20);
  uint32_t second_size = le32(data + 24);
  uint32_t tags_addr = le32(data + 32), page = le32(data + 36);
  uint32_t version = le32(data + 40);
  require(version == 0 && second_size == 0 && page == PAGE, "only Android boot v0 page 2048 is supported");
  require(kernel_size > 0 && kernel_size <= MAX_KERNEL && kernel_size <= image->size - page, "kernel exceeds source");
  size_t ramdisk_start = align((size_t)page + kernel_size, page);
  require(ramdisk_size > 0 && ramdisk_size <= MAX_RAMDISK && ramdisk_start + ramdisk_size <= image->size,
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
  require(!memcmp(ramdisk, "070701", 6) || !memcmp(ramdisk, "070702", 6), "ramdisk is not a cpio archive");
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
  put32(payload + 88, kernel_addr);
  put32(payload + 92, ramdisk_addr);
  put32(payload + 96, tags_addr);
  put32(payload + 100, page);
  unsigned char hash[32];
  sha256(hash, kernel.data, kernel.size); memcpy(payload + 104, hash, 32);
  sha256(hash, kernel.data, kernel.size); memcpy(payload + 136, hash, 32);
  sha256(hash, ramdisk, ramdisk_size); memcpy(payload + 168, hash, 32);
  sha256(hash, dtb, dtb_size); memcpy(payload + 200, hash, 32);
  sha256(hash, data, image->size); memcpy(payload + 232, hash, 32);
  copy_cmdline(payload + 264, 1536, data);
  memcpy(payload + AUX_HEADER, kernel.data, kernel.size);
  memcpy(payload + ramdisk_offset, ramdisk, ramdisk_size);
  memcpy(payload + dtb_offset, dtb, dtb_size);
  free(kernel.data);
  struct blob result = {payload, total};
  return result;
}

int main(int argc, char **argv) {
  if (argc != 5 || strcmp(argv[1], "generate")) {
    fprintf(stderr, "usage: piano-auxos-efi generate IMAGE TEMPLATE OUTPUT\n");
    return 2;
  }
  struct blob image = read_file(argv[2]);
  struct blob template_blob = read_file(argv[3]);
  struct blob payload = make_payload(&image);
  struct blob output = append_payload(&template_blob, &payload);
  unsigned char digest[32];
  sha256(digest, output.data, output.size);
  char hex[65];
  for (size_t i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  write_file(argv[4], output.data, output.size);
  printf("{\"output\":\"%s\",\"bytes\":%zu,\"sha256\":\"%s\",\"payload_bytes\":%zu}\n",
         argv[4], output.size, hex, payload.size);
  free(image.data); free(template_blob.data); free(payload.data); free(output.data);
  return 0;
}
