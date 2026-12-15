// SPDX-License-Identifier: GPL-3.0-or-later
#include "protocol_version.h"
#include "crypto.h"
#include <iomanip>
#include <iostream>
#include <openssl/crypto.h>

int main() {
    auto key = crypto::key::generate_x448_keypair();
    auto public_key = key.public_key();
    auto parsed = crypto::key::from_public_key(public_key);
    std::cout << "{\"protocol_hash\":\"" << std::hex << std::setw(16) << std::setfill('0')
              << wivrn::protocol_version << "\",\"revision\":" << std::dec << wivrn::protocol_revision
              << ",\"x448_public_key_roundtrip\":" << (parsed.public_key() == public_key ? "true" : "false")
              << ",\"openssl\":\"" << OpenSSL_version(OPENSSL_VERSION) << "\"}\n";
    return parsed.public_key() == public_key ? 0 : 1;
}
