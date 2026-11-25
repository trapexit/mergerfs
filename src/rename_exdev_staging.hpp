/*
  ISC License

  Copyright (c) 2026, Antonio SJ Musumeci <trapexit@spawn.link>

  Permission to use, copy, modify, and/or distribute this software for any
  purpose with or without fee is hereby granted, provided that the above
  copyright notice and this permission notice appear in all copies.

  THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
  WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
  MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
  ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
  WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
  ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
  OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
*/

#pragma once

#include "fs_path.hpp"
#include "str.hpp"

#include <string>

// Branch-relative directory where the rename-exdev fallback stages an
// inode it cannot rename into place, and under which the published
// replacement symlinks resolve. Every fusepath beneath this component
// denotes a staged entry rather than an ordinary file.
namespace rename_exdev
{
  static const std::string STAGING_DIR = ".mergerfs_rename_exdev";

  inline
  bool
  is_staged(const fs::path &fusepath_)
  {
    static const std::string prefix = STAGING_DIR + '/';

    return str::startswith(fusepath_.native(),prefix);
  }
}
