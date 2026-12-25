#pragma once

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#include <zen-remote/server/gl-base-technique.h>

#include "zen/renderer/gl-base-technique.h"

struct znr_gl_base_technique {
  std::unique_ptr<zen::remote::server::IGlBaseTechnique> proxy;

  // The last value sent for each uniform. The headset keeps uniforms until
  // they change, so an unchanged one isn't sent again: each is a message of
  // its own, and resending them all on every move made dragging lag.
  std::unordered_map<std::string, std::vector<uint8_t>> sent_uniforms;

  /** Whether this value differs from the last one sent (and remembers it). */
  bool UniformChanged(const std::string &key, const void *value, size_t bytes)
  {
    auto bytes_begin = static_cast<const uint8_t *>(value);
    auto &last = sent_uniforms[key];
    if (last.size() == bytes &&
        std::equal(last.begin(), last.end(), bytes_begin)) {
      return false;
    }
    last.assign(bytes_begin, bytes_begin + bytes);
    return true;
  }
};
