/*
    Copyright (c) 2026 Mulberry contributors. All rights reserved.

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

// The encrypted session of the Secret Service API (OAUTH2-PLAN.md, task
// 2.4c), algorithm "dh-ietf1024-sha256-aes128-cbc-pkcs7", with OpenSSL 3 and
// without D-Bus or Mulberry dependencies:
//
// - key exchange: Diffie-Hellman in the 1024-bit MODP group of RFC 2409
//   (Second Oakley Group, generator 2); the public keys travel as big-endian
//   byte arrays in OpenSession;
// - the AES key: HKDF-SHA256 (RFC 5869) without salt or info, over the shared
//   secret left-padded to 128 bytes; 16 bytes long;
// - each secret: AES-128-CBC with PKCS#7 padding; its random IV is the
//   secret's "parameters".
//
// Either side can use it: the client calls Start(), sends its public key,
// and calls Finish() with the service's.  The tests use two objects as the
// two sides.

#ifndef __CSECRETSERVICECRYPTO__MULBERRY__
#define __CSECRETSERVICECRYPTO__MULBERRY__

#include <memory>
#include <string>
#include <vector>

class CSecretServiceCrypto
{
public:
	typedef std::vector<unsigned char> Bytes;

	static const char* const cAlgorithm;		// "dh-ietf1024-sha256-aes128-cbc-pkcs7"

	CSecretServiceCrypto();
	~CSecretServiceCrypto();					// wipes the keys

	// A new key pair; its public key, for OpenSession
	bool Start(Bytes& public_key);
	// The other side's public key: derives the AES key, and drops the
	// private key.  False for a key out of range (0, 1, p - 1 or more).
	bool Finish(const Bytes& peer_public_key);
	bool IsReady() const
	{
		return mReady;
	}

	// A secret for the other side: a new random IV ("parameters") and the
	// encrypted value
	bool Encrypt(const std::string& plain, Bytes& iv, Bytes& cipher) const;
	// A secret from the other side.  False for an IV that is not 16 bytes,
	// a length that is not a multiple of 16, or wrong padding.
	bool Decrypt(const Bytes& iv, const Bytes& cipher, std::string& plain) const;

	// Why the last call failed, without secrets
	const std::string& GetError() const
	{
		return mError;
	}

	// HKDF-SHA256 without salt and info (public for tests)
	static bool Hkdf(const unsigned char* ikm, size_t ikm_length, unsigned char* out, size_t out_length);

private:
	struct Private;
	std::unique_ptr<Private>	mPrivate;		// the key pair, until Finish()
	unsigned char				mKey[16];
	bool						mReady;
	mutable std::string			mError;

	bool Fail(const char* what) const;

	CSecretServiceCrypto(const CSecretServiceCrypto&);
	CSecretServiceCrypto& operator=(const CSecretServiceCrypto&);
};

#endif
