#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <esp_random.h>
#include <mbedtls/ecp.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>

namespace DeviceCertificate {
// Generate the server identity on the device; clients establish trust using
// the public-key fingerprint shown locally rather than an external CA account.
inline int random(void*, unsigned char* output, size_t length) {
  esp_fill_random(output, length);
  return 0;
}

inline bool create(uint8_t* certificate, size_t certificateCapacity, size_t& certificateLength, uint8_t* privateKey, size_t privateKeyCapacity, size_t& privateKeyLength) {
  static constexpr unsigned char subjectAltName[] = {0x30, 0x1c, 0x82, 0x14, 'c', 'h', 'a', 'm', 'b', 'e', 'r', '-', 'h', 'e', 'a', 't', 'e', 'r', '.', 'l', 'o', 'c', 'a', 'l', 0x87, 0x04, 192, 168, 4, 1};
  static constexpr unsigned char serverAuth[] = {0x30, 0x0a, 0x06, 0x08, 0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, 0x01};
  unsigned char serial[16] = {};
  random(nullptr, serial, sizeof(serial));
  serial[0] &= 0x7f;
  if (!serial[0] && !serial[1]) {
    serial[1] = 1;
  }

  mbedtls_pk_context key;
  mbedtls_pk_init(&key);
  mbedtls_x509write_cert writer;
  mbedtls_x509write_crt_init(&writer);
  bool ok = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) == 0 && mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), random, nullptr) == 0;
  if (ok) {
    mbedtls_x509write_crt_set_version(&writer, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&writer, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&writer, &key);
    mbedtls_x509write_crt_set_issuer_key(&writer, &key);
    ok = mbedtls_x509write_crt_set_serial_raw(&writer, serial, sizeof(serial)) == 0 && mbedtls_x509write_crt_set_validity(&writer, "20200101000000", "20400101000000") == 0 && mbedtls_x509write_crt_set_subject_name(&writer, "CN=chamber-heater.local,O=Chamber Heater") == 0 &&
         mbedtls_x509write_crt_set_issuer_name(&writer, "CN=chamber-heater.local,O=Chamber Heater") == 0 && mbedtls_x509write_crt_set_basic_constraints(&writer, 0, -1) == 0 && mbedtls_x509write_crt_set_key_usage(&writer, MBEDTLS_X509_KU_DIGITAL_SIGNATURE) == 0 &&
         mbedtls_x509write_crt_set_extension(&writer, MBEDTLS_OID_SUBJECT_ALT_NAME, MBEDTLS_OID_SIZE(MBEDTLS_OID_SUBJECT_ALT_NAME), 0, subjectAltName, sizeof(subjectAltName)) == 0 &&
         mbedtls_x509write_crt_set_extension(&writer, MBEDTLS_OID_EXTENDED_KEY_USAGE, MBEDTLS_OID_SIZE(MBEDTLS_OID_EXTENDED_KEY_USAGE), 0, serverAuth, sizeof(serverAuth)) == 0 && mbedtls_x509write_crt_pem(&writer, certificate, certificateCapacity, random, nullptr) == 0 &&
         mbedtls_pk_write_key_pem(&key, privateKey, privateKeyCapacity) == 0;
  }
  if (ok) {
    certificateLength = strlen(reinterpret_cast<const char*>(certificate));
    privateKeyLength = strlen(reinterpret_cast<const char*>(privateKey));
    ok = certificateLength > 0 && privateKeyLength > 0 && certificateLength < certificateCapacity && privateKeyLength < privateKeyCapacity;
  }
  if (!ok) {
    memset(certificate, 0, certificateCapacity);
    memset(privateKey, 0, privateKeyCapacity);
    certificateLength = privateKeyLength = 0;
  }
  memset(serial, 0, sizeof(serial));
  mbedtls_x509write_crt_free(&writer);
  mbedtls_pk_free(&key);
  return ok;
}
}
