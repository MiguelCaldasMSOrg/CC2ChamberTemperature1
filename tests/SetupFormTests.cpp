#include "../firmware/ChamberHeater/SetupForm.h"

#include <assert.h>
#include <string.h>

int main() {
  char ssid[33] = {};
  char password[64] = {};
  const char valid[] = "ssid=Lab+Network&password=heater%2Bsafe";
  assert(SetupForm::parse(valid, sizeof(valid) - 1, ssid, password));
  assert(strcmp(ssid, "Lab Network") == 0);
  assert(strcmp(password, "heater+safe") == 0);

  const char duplicate[] = "ssid=one&ssid=two&password=password";
  assert(!SetupForm::parse(duplicate, sizeof(duplicate) - 1, ssid, password));
  const char unknown[] = "ssid=one&password=password&token=secret";
  assert(!SetupForm::parse(unknown, sizeof(unknown) - 1, ssid, password));
  const char malformed[] = "ssid=one&password=bad%2";
  assert(!SetupForm::parse(malformed, sizeof(malformed) - 1, ssid, password));
  const char nulEscape[] = "ssid=one&password=secret%00tail";
  assert(!SetupForm::parse(nulEscape, sizeof(nulEscape) - 1, ssid, password));
  const char shortPassword[] = "ssid=one&password=short";
  assert(!SetupForm::parse(shortPassword, sizeof(shortPassword) - 1, ssid, password));
  const char embeddedNul[] = {'s', 's', 'i', 'd', '=', 'o', 'n', 'e', '&', 'p', 'a', 's', 's', 'w', 'o', 'r', 'd', '=', 'p', 'a', 's', 's', 'w', 'o', 'r', 'd', '\0', 'x'};
  assert(!SetupForm::parse(embeddedNul, sizeof(embeddedNul), ssid, password));
  const char oversizedSsid[] = "ssid=123456789012345678901234567890123&password=password";
  assert(!SetupForm::parse(oversizedSsid, sizeof(oversizedSsid) - 1, ssid, password));
}
