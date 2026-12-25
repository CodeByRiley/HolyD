#include "test_runner.h"

#include "../frontend/parser/parser.h"
#include "../runtime/vm/compiler.h"
#include "../semantic/resolve.h"
#include "../semantic/typecheck.h"
#include "driver.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Listing a directory is the one thing the driver needs that is not standard
 * C. TOS answers it with a syscall that packs several names per call;
 * everywhere else has dirent. See get_test_files. */
#if defined(_WIN32) || defined(__linux__)
#include <dirent.h>
#else
#include <lib/syscall.h>
#endif

/* A growable NUL-separated list of names, terminated by an empty one. */
struct name_list {
  char *buf;
  size_t len;
  size_t capacity;
};

/* Append `name` if it is a .hd file. Returns 0 only on allocation failure ,
 * a name that is not ours is a success with nothing added. */
static int name_list_add(struct name_list *list, const char *name) {
  size_t len = strlen(name);
  if (len < 3 || strcmp(name + len - 3, ".hd") != 0)
    return 1;

  if (list->len + len + 2 > list->capacity) {
    size_t capacity = list->capacity ? list->capacity : 4096;
    while (list->len + len + 2 > capacity)
      capacity *= 2;

    char *grown = realloc(list->buf, capacity);
    if (!grown)
      return 0;
    list->buf = grown;
    list->capacity = capacity;
  }

  memcpy(list->buf + list->len, name, len + 1);
  list->len += len + 1;
  return 1;
}

// Returns a packed buffer of filenames (each null-terminated, double-null at
// end). Caller must free() this buffer when done.
static char *get_test_files(const char *dir) {
  struct name_list list;
  list.capacity = 4096;
  list.len = 0;
  list.buf = malloc(list.capacity);
  if (!list.buf)
    return NULL;

#if defined(_WIN32) || defined(__linux__)
  /* dirent hands back one name per call. */
  DIR *handle = opendir(dir);
  if (handle != NULL) {
    struct dirent *entry;
    while ((entry = readdir(handle)) != NULL) {
      if (!name_list_add(&list, entry->d_name)) {
        closedir(handle);
        free(list.buf);
        return NULL;
      }
    }
    closedir(handle);
  }
#else
  /* readdir_path packs as many names as fit into one buffer per call, so
   * there is an inner walk over that buffer as well as the outer loop. */
  unsigned index = 0;
  char buf[1024];
  long bytes_read;

  while ((bytes_read = readdir_path(dir, &index, buf, sizeof(buf) - 1)) > 0) {
    buf[bytes_read] = '\0'; // Null-terminate what we just read

    for (long i = 0; i < bytes_read;) {
      if (buf[i] == '\0') {
        i++;
        continue;
      }

      char *filename = &buf[i];
      size_t len = strlen(filename);

      if (!name_list_add(&list, filename)) {
        free(list.buf);
        return NULL;
      }

      i += (long)len; // Skip to the end of the current filename
    }
  }
#endif

  // Double null-terminate the end of the buffer so the consumer knows to stop
  if (list.len + 1 > list.capacity) {
    char *grown = realloc(list.buf, list.len + 1);
    if (!grown) {
      free(list.buf);
      return NULL;
    }
    list.buf = grown;
  }
  list.buf[list.len] = '\0';

  return list.buf;
}

int HDRunTests(const char *directory) {
  int success = 0, failure = 0;

  /* NUL-separated .hd paths. */
  char *files = get_test_files(directory);
  if (files == NULL || files[0] == '\0') {
    printf("holyd: no .hd test files found in %s/\n", directory);
    if (files)
      free(files);
    return 1;
  }

  char *current = files;
  while (*current != '\0') {
    // Construct the full path, e.g. "holyd/tests/filename.hd"
    char full_path[1024];
    snprintf(full_path, sizeof(full_path), "%s/%s", directory, current);

    printf("holyd: running %s... ", full_path);
    fflush(stdout);

    // Use full_path instead of current
    char *source = HDReadSourceFile(full_path);
    if (source == NULL) {
      printf("holyd: failed to read %s\n", full_path);
      failure++;
      current += strlen(current) + 1; // Move to next string
      continue;
    }

    Parser parser;
    ParserInit(&parser, source);
    ASTNode *program = ParseProgram(&parser);

    if (program == NULL) {
      printf("holyd: failed to parse %s\n", full_path);
      failure++;
    } else {
      HDResolution resolution;
      HDTypeCheck types;
      HDProgram bytecode;
      HDTypeCheckInit(&types);
      HDProgramInit(&bytecode);

      if (!HDResolveProgram(program, &resolution)) {
        printf("holyd: failed to resolve %s\n", full_path);
        failure++;
      } else if (!HDTypeCheckProgram(program, &resolution, &types)) {
        printf("holyd: failed to type-check %s\n", full_path);
        failure++;
      } else if (!HDCompileProgram(program, &resolution, &bytecode)) {
        printf("holyd: failed to compile %s\n", full_path);
        failure++;
      } else if (!HDRunProgram(&bytecode)) {
        printf("holyd: failed to run %s\n", full_path);
        failure++;
      } else {
        printf("holyd: passed %s\n", full_path);
        success++;
      }
      HDTypeCheckFree(&types);
      HDResolutionFree(&resolution);
    }

    free(source);
    current += strlen(current) + 1; // Move to next string
  }

  free(files);

  printf("\n--- Results ---\n");
  printf("holyd: success: %d, Failure: %d\n", success, failure);
  return failure > 0 ? 1 : 0;
}
