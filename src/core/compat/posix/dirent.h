#pragma once
#include "../win_posix.hpp"
#include <filesystem>
#include <new>

struct dirent {
  char d_name[1024];
};

struct DIR {
  std::filesystem::directory_iterator it;
  std::filesystem::directory_iterator end;
  dirent entry;
  bool valid;
};

inline DIR* opendir(const char* path) {
  std::error_code ec;
  DIR* d = new (std::nothrow) DIR{std::filesystem::directory_iterator(path, ec),
                                  std::filesystem::directory_iterator(), dirent{}, !ec};
  if (ec) {
    errno = ENOENT;
    return nullptr;
  }
  return d;
}

inline struct dirent* readdir(DIR* d) {
  if (!d || !d->valid || d->it == d->end)
    return nullptr;
  const std::string name = d->it->path().filename().string();
  std::snprintf(d->entry.d_name, sizeof d->entry.d_name, "%s", name.c_str());
  ++d->it;
  return &d->entry;
}

inline int closedir(DIR* d) {
  delete d;
  return 0;
}
