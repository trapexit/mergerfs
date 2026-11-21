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

#include "config_set.hpp"

#include "str.hpp"

#include <mutex>


ConfigSet::ConfigSet(const std::string &str_)
{
  from_string(str_);
}

std::string
ConfigSet::to_string(void) const
{
  std::shared_lock<std::shared_mutex> lk(_mutex);

  return str::join(_set,'|');
}

int
ConfigSet::from_string(const std::string_view str_)
{
  auto tmp = str::split_to_set(str_,'|');
  std::unique_lock<std::shared_mutex> lk(_mutex);

  _set.swap(tmp);

  return 0;
}

std::size_t
ConfigSet::count(const std::string &key_) const
{
  std::shared_lock<std::shared_mutex> lk(_mutex);

  return _set.count(key_);
}
