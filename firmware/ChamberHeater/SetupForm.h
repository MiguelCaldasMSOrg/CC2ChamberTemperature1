#pragma once

#include <stddef.h>
#include <string.h>

namespace SetupForm {
// The temporary setup AP accepts exactly one SSID and password field; rejecting
// duplicate or extra fields avoids ambiguous credential selection.
inline int hexValue(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

inline bool decode(const char* input, size_t length, char* output, size_t capacity, size_t& decoded, bool password) {
  decoded = 0;
  for (size_t i = 0; i < length; ++i) {
    unsigned char value = static_cast<unsigned char>(input[i]);
    if (value == '+') {
      value = ' ';
    } else if (value == '%') {
      if (length - i < 3) {
        return false;
      }
      const int high = hexValue(input[++i]);
      const int low = hexValue(input[++i]);
      if (high < 0 || low < 0) {
        return false;
      }
      value = static_cast<unsigned char>((high << 4) | low);
    }
    if (decoded >= capacity - 1 || value == 0 || (password && (value < 32 || value > 126)) || (!password && (value < 32 || value == 127))) {
      return false;
    }
    output[decoded++] = static_cast<char>(value);
  }
  output[decoded] = '\0';
  return true;
}

inline bool parse(const char* body, size_t length, char (&ssid)[33], char (&password)[64]) {
  memset(ssid, 0, sizeof(ssid));
  memset(password, 0, sizeof(password));
  bool haveSsid = false;
  bool havePassword = false;
  size_t position = 0;
  while (position < length) {
    size_t equal = position;
    while (equal < length && body[equal] != '=' && body[equal] != '&') {
      ++equal;
    }
    if (equal == position || equal == length || body[equal] != '=') {
      return false;
    }
    size_t end = equal + 1;
    while (end < length && body[end] != '&') {
      ++end;
    }
    const char* value = body + equal + 1;
    const size_t valueLength = end - equal - 1;
    if (equal - position == 4 && memcmp(body + position, "ssid", 4) == 0) {
      size_t decoded = 0;
      if (haveSsid || !decode(value, valueLength, ssid, sizeof(ssid), decoded, false) || decoded == 0 || decoded > 32) {
        return false;
      }
      haveSsid = true;
    } else if (equal - position == 8 && memcmp(body + position, "password", 8) == 0) {
      size_t decoded = 0;
      if (havePassword || !decode(value, valueLength, password, sizeof(password), decoded, true) || decoded < 8 || decoded > 63) {
        return false;
      }
      havePassword = true;
    } else {
      return false;
    }
    position = end + 1;
  }
  return haveSsid && havePassword;
}
}
