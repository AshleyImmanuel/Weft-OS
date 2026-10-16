#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zefite/image_builder.h"
#include "zefite/errno.h"

static void print_usage(const char* prog) {
    printf("Zefite OS VM Disk Image Builder\n");
    printf("Usage: %s [options]\n", prog);
    printf("Options:\n");
    printf("  --kernel <file>      Path to freestanding kernel binary\n");
    printf("  --output <file>      Destination path for raw disk image (default: zefite_disk.img)\n");
    printf("  --manifest <file>    Destination path for JSON metadata manifest\n");
    printf("  --size-mb <size>     Total disk image size in MiB (default: 32)\n");
    printf("  --deterministic      Generate bit-for-bit reproducible image with pinned timestamps\n");
    printf("  --label <label>      Ext2 filesystem volume label (default: zefite_root)\n");
    printf("  --help               Display this help message\n");
}

int main(int argc, char* argv[]) {
    const char* kernel_path = NULL;
    const char* output_path = "build/zefite_disk.img";
    const char* manifest_path = "build/image_manifest.json";
    const char* volume_label = "zefite_root";
    uint32_t size_mb = 32;
    bool deterministic = true;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--kernel") == 0 && i + 1 < argc) {
            kernel_path = argv[++i];
        } else if (strcmp(argv[i], "--output") == 0 && i + 1 < argc) {
            output_path = argv[++i];
        } else if (strcmp(argv[i], "--manifest") == 0 && i + 1 < argc) {
            manifest_path = argv[++i];
        } else if (strcmp(argv[i], "--size-mb") == 0 && i + 1 < argc) {
            size_mb = (uint32_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--deterministic") == 0) {
            deterministic = true;
        } else if (strcmp(argv[i], "--non-deterministic") == 0) {
            deterministic = false;
        } else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) {
            volume_label = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }

    if (size_mb < 8 || size_mb > 256) {
        fprintf(stderr, "Error: Invalid image size %u MiB (must be between 8 and 256 MiB)\n", size_mb);
        return 1;
    }

    image_builder_config_t cfg;
    image_builder_config_init_default(&cfg);
    cfg.total_sectors = (size_mb * 1024 * 1024) / 512;
    cfg.volume_label = volume_label;
    cfg.deterministic = deterministic;

    uint8_t* kbuf = NULL;
    size_t ksize = 0;
    if (kernel_path) {
        FILE* kfp = fopen(kernel_path, "rb");
        if (!kfp) {
            fprintf(stderr, "Error: Cannot open kernel file %s\n", kernel_path);
            return 1;
        }
        fseek(kfp, 0, SEEK_END);
        ksize = (size_t)ftell(kfp);
        fseek(kfp, 0, SEEK_SET);

        kbuf = (uint8_t*)malloc(ksize);
        if (!kbuf) {
            fclose(kfp);
            fprintf(stderr, "Error: Memory allocation failed for kernel payload (%zu bytes)\n", ksize);
            return 1;
        }
        if (fread(kbuf, 1, ksize, kfp) != ksize) {
            fclose(kfp);
            free(kbuf);
            fprintf(stderr, "Error: Failed to read kernel binary\n");
            return 1;
        }
        fclose(kfp);

        cfg.kernel_payload = kbuf;
        cfg.kernel_payload_size = ksize;
        printf("Loaded kernel binary: %s (%zu bytes)\n", kernel_path, ksize);
    }

    printf("Building Zefite VM disk image (%u MiB, deterministic: %s)...\n",
           size_mb, deterministic ? "true" : "false");

    image_manifest_info_t manifest;
    int err = image_builder_write_files(&cfg, output_path, manifest_path, &manifest);
    if (kbuf) {
        free(kbuf);
    }

    if (err != EOK) {
        fprintf(stderr, "Error: Image generation failed with code %d\n", err);
        return 1;
    }

    printf("Image build successful:\n");
    printf("  Disk Image:     %s (%llu bytes)\n", output_path, (unsigned long long)manifest.image_size_bytes);
    printf("  Image SHA-256:  %s\n", manifest.image_sha256);
    if (manifest.kernel_size_bytes > 0) {
        printf("  Kernel SHA-256: %s\n", manifest.kernel_sha256);
    }
    if (manifest_path) {
        printf("  Manifest File:  %s\n", manifest_path);
    }

    return 0;
}
