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

// The algorithm: the Secret Service specification, "Transfer of Secrets",
// https://specifications.freedesktop.org/secret-service-spec/ (version 0.2);
// the same choices as libsecret and gnome-keyring (shared secret padded to the
// prime's length, HKDF without salt or info).

#include "CSecretServiceCrypto.h"

#include <openssl/opensslv.h>
#if OPENSSL_VERSION_MAJOR < 3
#error "The Secret Service encrypted session needs OpenSSL 3.0 or later (or configure --disable-secret-service)"
#endif

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/dh.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>

#include <cstring>

const char* const CSecretServiceCrypto::cAlgorithm = "dh-ietf1024-sha256-aes128-cbc-pkcs7";

namespace
{

const size_t cPrimeBytes = 128;		// 1024 bits
const size_t cKeyBytes = 16;		// AES-128
const size_t cBlockBytes = 16;		// the AES block, and the IV

// Owners of OpenSSL objects
struct FreePkey { void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); } };
struct FreePkeyCtx { void operator()(EVP_PKEY_CTX* p) const { EVP_PKEY_CTX_free(p); } };
struct FreeBn { void operator()(BIGNUM* p) const { BN_free(p); } };
struct FreeParamBld { void operator()(OSSL_PARAM_BLD* p) const { OSSL_PARAM_BLD_free(p); } };
struct FreeParams { void operator()(OSSL_PARAM* p) const { OSSL_PARAM_free(p); } };
struct FreeKdf { void operator()(EVP_KDF* p) const { EVP_KDF_free(p); } };
struct FreeKdfCtx { void operator()(EVP_KDF_CTX* p) const { EVP_KDF_CTX_free(p); } };
struct FreeCipherCtx { void operator()(EVP_CIPHER_CTX* p) const { EVP_CIPHER_CTX_free(p); } };
typedef std::unique_ptr<EVP_PKEY, FreePkey> Pkey;
typedef std::unique_ptr<EVP_PKEY_CTX, FreePkeyCtx> PkeyCtx;
typedef std::unique_ptr<BIGNUM, FreeBn> Bn;
typedef std::unique_ptr<OSSL_PARAM_BLD, FreeParamBld> ParamBld;
typedef std::unique_ptr<OSSL_PARAM, FreeParams> Params;
typedef std::unique_ptr<EVP_KDF, FreeKdf> Kdf;
typedef std::unique_ptr<EVP_KDF_CTX, FreeKdfCtx> KdfCtx;
typedef std::unique_ptr<EVP_CIPHER_CTX, FreeCipherCtx> CipherCtx;

// The group's parameters (p of RFC 2409's Second Oakley Group, g = 2), and a
// public key when given
Pkey MakeKey(const BIGNUM* public_key, int selection)
{
	Bn p(BN_get_rfc2409_prime_1024(nullptr));
	Bn g(BN_new());
	ParamBld build(OSSL_PARAM_BLD_new());
	if (!p || !g || !build || !BN_set_word(g.get(), 2) ||
		!OSSL_PARAM_BLD_push_BN(build.get(), OSSL_PKEY_PARAM_FFC_P, p.get()) ||
		!OSSL_PARAM_BLD_push_BN(build.get(), OSSL_PKEY_PARAM_FFC_G, g.get()) ||
		(public_key && !OSSL_PARAM_BLD_push_BN(build.get(), OSSL_PKEY_PARAM_PUB_KEY, public_key)))
		return Pkey();
	Params params(OSSL_PARAM_BLD_to_param(build.get()));
	PkeyCtx context(EVP_PKEY_CTX_new_from_name(nullptr, "DH", nullptr));
	EVP_PKEY* key = nullptr;
	if (!params || !context || EVP_PKEY_fromdata_init(context.get()) <= 0 ||
		EVP_PKEY_fromdata(context.get(), &key, selection, params.get()) <= 0)
		return Pkey();
	return Pkey(key);
}

} // namespace

struct CSecretServiceCrypto::Private
{
	Pkey	mKeyPair;
};

CSecretServiceCrypto::CSecretServiceCrypto()
	: mReady(false)
{
	std::memset(mKey, 0, sizeof(mKey));
}

CSecretServiceCrypto::~CSecretServiceCrypto()
{
	OPENSSL_cleanse(mKey, sizeof(mKey));
}

bool CSecretServiceCrypto::Fail(const char* what) const
{
	// OpenSSL's reason, if any: names and codes, never data
	mError = what;
	const unsigned long code = ERR_peek_last_error();
	if (code != 0)
	{
		char text[256];
		ERR_error_string_n(code, text, sizeof(text));
		mError += std::string(" (") + text + ")";
	}
	ERR_clear_error();
	return false;
}

bool CSecretServiceCrypto::Start(Bytes& public_key)
{
	mReady = false;
	OPENSSL_cleanse(mKey, sizeof(mKey));
	mPrivate.reset(new Private);

	Pkey params = MakeKey(nullptr, EVP_PKEY_KEY_PARAMETERS);
	if (!params)
		return Fail("DH parameters");
	PkeyCtx context(EVP_PKEY_CTX_new_from_pkey(nullptr, params.get(), nullptr));
	EVP_PKEY* pair = nullptr;
	if (!context || EVP_PKEY_keygen_init(context.get()) <= 0 || EVP_PKEY_generate(context.get(), &pair) <= 0)
		return Fail("DH key generation");
	mPrivate->mKeyPair.reset(pair);

	BIGNUM* mine = nullptr;
	if (EVP_PKEY_get_bn_param(pair, OSSL_PKEY_PARAM_PUB_KEY, &mine) <= 0)
		return Fail("DH public key");
	Bn owned(mine);
	public_key.assign(BN_num_bytes(mine), 0);
	BN_bn2bin(mine, public_key.data());
	return true;
}

bool CSecretServiceCrypto::Finish(const Bytes& peer_public_key)
{
	if (!mPrivate || !mPrivate->mKeyPair)
		return Fail("no key pair (Start() not called)");
	if (peer_public_key.empty() || peer_public_key.size() > cPrimeBytes)
		return Fail("the other side's public key has a wrong length");

	Bn theirs(BN_bin2bn(peer_public_key.data(), (int) peer_public_key.size(), nullptr));
	Pkey peer = theirs ? MakeKey(theirs.get(), EVP_PKEY_PUBLIC_KEY) : Pkey();
	if (!peer)
		return Fail("the other side's public key");

	// The shared secret, padded on the left to the prime's length; the peer's
	// key is checked (1 < key < p - 1)
	PkeyCtx context(EVP_PKEY_CTX_new_from_pkey(nullptr, mPrivate->mKeyPair.get(), nullptr));
	unsigned char shared[cPrimeBytes];
	size_t length = sizeof(shared);
	if (!context || EVP_PKEY_derive_init(context.get()) <= 0 || EVP_PKEY_CTX_set_dh_pad(context.get(), 1) <= 0 ||
		EVP_PKEY_derive_set_peer_ex(context.get(), peer.get(), 1) <= 0)
		return Fail("the other side's public key is not acceptable");
	if (EVP_PKEY_derive(context.get(), shared, &length) <= 0 || length != sizeof(shared))
	{
		OPENSSL_cleanse(shared, sizeof(shared));
		return Fail("DH shared secret");
	}

	const bool derived = Hkdf(shared, sizeof(shared), mKey, sizeof(mKey));
	OPENSSL_cleanse(shared, sizeof(shared));
	if (!derived)
		return Fail("HKDF");
	mPrivate.reset();		// the private key is not needed any more
	mReady = true;
	mError.clear();
	return true;
}

bool CSecretServiceCrypto::Hkdf(const unsigned char* ikm, size_t ikm_length, unsigned char* out, size_t out_length)
{
	Kdf kdf(EVP_KDF_fetch(nullptr, "HKDF", nullptr));
	KdfCtx context(kdf ? EVP_KDF_CTX_new(kdf.get()) : nullptr);
	if (!context)
		return false;
	char digest[] = "SHA256";
	OSSL_PARAM params[] =
	{
		OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digest, 0),
		OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, const_cast<unsigned char*>(ikm), ikm_length),
		OSSL_PARAM_construct_end()
	};
	return EVP_KDF_derive(context.get(), out, out_length, params) > 0;
}

bool CSecretServiceCrypto::Encrypt(const std::string& plain, Bytes& iv, Bytes& cipher) const
{
	if (!mReady)
		return Fail("no session key");
	iv.assign(cBlockBytes, 0);
	if (RAND_bytes(iv.data(), (int) iv.size()) != 1)
		return Fail("random IV");

	CipherCtx context(EVP_CIPHER_CTX_new());
	cipher.assign(plain.size() + cBlockBytes, 0);
	int written = 0;
	int last = 0;
	if (!context || EVP_EncryptInit_ex(context.get(), EVP_aes_128_cbc(), nullptr, mKey, iv.data()) != 1 ||
		EVP_EncryptUpdate(context.get(), cipher.data(), &written,
			reinterpret_cast<const unsigned char*>(plain.data()), (int) plain.size()) != 1 ||
		EVP_EncryptFinal_ex(context.get(), cipher.data() + written, &last) != 1)
	{
		cipher.clear();
		return Fail("AES encryption");
	}
	cipher.resize(written + last);
	return true;
}

bool CSecretServiceCrypto::Decrypt(const Bytes& iv, const Bytes& cipher, std::string& plain) const
{
	if (!mReady)
		return Fail("no session key");
	if (iv.size() != cBlockBytes)
		return Fail("the secret's parameters are not a 16-byte IV");
	if (cipher.empty() || cipher.size() % cBlockBytes != 0)
		return Fail("the secret's length is not a multiple of the AES block");

	CipherCtx context(EVP_CIPHER_CTX_new());
	std::string result(cipher.size() + cBlockBytes, '\0');
	unsigned char* out = reinterpret_cast<unsigned char*>(&result[0]);
	int written = 0;
	int last = 0;
	if (!context || EVP_DecryptInit_ex(context.get(), EVP_aes_128_cbc(), nullptr, mKey, iv.data()) != 1 ||
		EVP_DecryptUpdate(context.get(), out, &written, cipher.data(), (int) cipher.size()) != 1 ||
		EVP_DecryptFinal_ex(context.get(), out + written, &last) != 1)
	{
		OPENSSL_cleanse(&result[0], result.size());
		return Fail("AES decryption (wrong key or padding)");
	}
	// The plain text, and nothing of it left behind in the work buffer
	if (!plain.empty())
		OPENSSL_cleanse(&plain[0], plain.size());
	plain.assign(result, 0, written + last);
	OPENSSL_cleanse(&result[0], result.size());
	return true;
}
