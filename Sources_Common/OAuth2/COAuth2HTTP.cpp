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

// OAuth2 over HTTP (OAUTH2-PLAN.md, task 5.1): the Bearer authorization of
// the DAV accounts

#include "COAuth2HTTP.h"

#include "CHTTPAuthorizationBearer.h"
#include "CINETAccount.h"
#include "CLogonRetry.h"
#include "COAuth2Tokens.h"
#include "CSecretStore.h"
#include "CTaskClasses.h"

#include <sodium.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace
{

// A token refused within this time of being obtained was refused as such;
// later, it had worked and has expired
const std::chrono::seconds cFreshTime(120);

oauth2bearer::ESource SourceOf(COAuth2Manager::ESource source)
{
	switch (source)
	{
	case COAuth2Manager::eRefreshed:
		return oauth2bearer::ESource::eRefreshed;
	case COAuth2Manager::eSignedIn:
		return oauth2bearer::ESource::eSignedIn;
	case COAuth2Manager::eFromMemory:
	default:
		return oauth2bearer::ESource::eMemory;
	}
}

// The failure shown to the user, as a logon failure of the account
void ShowFailure(const std::string& message)
{
	CStopAlertRsrcTxtTask* task = new CStopAlertRsrcTxtTask("Error::INET::NoBadLogon", message.c_str());
	task->Go();
}

// A token is a credential: never over HTTP without TLS, but to this machine
// (a local test server), as the mail protocols (task 4.6)
bool EncryptedOrLocal(const CINETAccount* acct)
{
	if ((acct->GetTLSType() == CINETAccount::eSSL) || (acct->GetTLSType() == CINETAccount::eSSLv3))
		return true;
	const char* server = acct->GetServerIP().c_str();
	return (::strncmp(server, "127.", 4) == 0) || (::strncmp(server, "localhost", 9) == 0) ||
		(::strncmp(server, "[::1]", 5) == 0);
}

}

COAuth2HTTPAuthorizer::~COAuth2HTTPAuthorizer()
{
	CSecretStore::Wipe(mToken);
}

void COAuth2HTTPAuthorizer::Forget()
{
	CSecretStore::Wipe(mToken);
	mToken.clear();
}

http::CHTTPAuthorization* COAuth2HTTPAuthorizer::Authorize(const CINETAccount* acct, const cdstrvect& www_authenticate,
	const std::function<void(bool)>& pause, const std::function<void(const cdstring&)>& log)
{
	// What the server says, and what to do
	std::vector<std::string> headers;
	for (const cdstring& header : www_authenticate)
		headers.push_back(header.c_str());
	const oauth2bearer::Challenge challenge = oauth2bearer::ParseChallenge(headers);
	const bool had_token = !mToken.empty();
	const bool fresh = had_token && (std::chrono::steady_clock::now() - mObtained < cFreshTime);
	const oauth2bearer::EStep step = oauth2bearer::NextStep(had_token, fresh, mSource, challenge);

	// The token sent was refused (or has expired): forgotten here and in the
	// manager, which would otherwise hand it out again
	if (had_token)
	{
		cdstring entry = "OAuth2: the server refused the token";
		if (!challenge.error.empty())
		{
			entry += " (";
			entry += challenge.error.c_str();
			entry += ")";
		}
		entry += fresh ? "" : ", obtained a while ago: expired";
		log(entry);
		if (COAuth2Tokens::Manager() != NULL)
			COAuth2Tokens::Manager()->InvalidateAccessToken(mProvider, mUser, mToken);
		Forget();
	}

	if (step == oauth2bearer::EStep::eGiveUp)
	{
		ShowFailure(oauth2bearer::FailureMessage(challenge));
		return (http::CHTTPAuthorization*) -1;
	}

	if (!EncryptedOrLocal(acct))
	{
		ShowFailure("The OAuth2 sign-in is never sent over a connection without encryption: choose SSL for this "
			"account (only a server on this machine, 127.0.0.1, is exempt).");
		return (http::CHTTPAuthorization*) -1;
	}

	// The token: from memory or refreshed, or from a new sign-in
	COAuth2Manager::Request request;
	std::string error;
	if (!COAuth2Tokens::MakeRequest(acct, request, error))
	{
		ShowFailure(error);
		return (http::CHTTPAuthorization*) -1;
	}
	const COAuth2Manager::Result token = COAuth2Tokens::TokenForLogon(request, step == oauth2bearer::EStep::eSignIn,
		pause);
	if (token.status != COAuth2Manager::eOK)
	{
		// Without network at an account's start: tried again later, not shown
		const bool network = (token.error.kind == oauth2::TokenError::Kind::Network) ||
								(token.error.kind == oauth2::TokenError::Kind::Timeout);
		if ((token.status != COAuth2Manager::eCancelled) && !(network && CLogonRetry::QuietNetworkFailure()))
			ShowFailure(token.message);
		return (http::CHTTPAuthorization*) -1;
	}
	mToken = token.access_token;
	mProvider = request.provider.id;
	mUser = request.user;
	mSource = SourceOf(token.source);
	mObtained = std::chrono::steady_clock::now();

	// For the log: where the token came from, and a fingerprint (not the
	// token) showing whether it changed
	unsigned char hash[crypto_hash_sha256_BYTES];
	crypto_hash_sha256(hash, reinterpret_cast<const unsigned char*>(mToken.data()), mToken.size());
	char fingerprint[9];
	::snprintf(fingerprint, sizeof(fingerprint), "%02x%02x%02x%02x", hash[0], hash[1], hash[2], hash[3]);
	cdstring entry = "OAuth2: token ";
	entry += fingerprint;
	entry += (token.source == COAuth2Manager::eRefreshed) ? " (refreshed)" :
				(token.source == COAuth2Manager::eSignedIn) ? " (new sign-in)" : " (from memory)";
	log(entry);

	// Debug switch MULBERRY_OAUTH2_BREAK_TOKEN: the first token of the run is
	// spoiled, so that the server refuses it and the refresh path runs
	std::string sent = mToken;
	if (COAuth2Tokens::SpoilThisToken())
	{
		sent += "-spoiled";
		log("OAuth2: debug: this token is spoiled on purpose (OAUTH2_BREAK_TOKEN in the environment)");
	}
	http::CHTTPAuthorization* result = new http::CHTTPAuthorizationBearer(sent);
	CSecretStore::Wipe(sent);
	return result;
}
