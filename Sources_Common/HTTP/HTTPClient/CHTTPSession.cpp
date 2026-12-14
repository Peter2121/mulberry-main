/*
    Copyright (c) 2007 Cyrus Daboo. All rights reserved.
    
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

/* 
	CHTTPSession.cpp

	Author:			
	Description:	<describe the CHTTPSession class here>
*/

#include "CHTTPSession.h"

#include "CHTTPAuthorization.h"
#include "CHTTPDefinitions.h"
#include "CHTTPRequestResponse.h"
#include "CLog.h"
#include "CPreferences.h"
#include "CTCPException.h"
#include "CTimingLog.h"
#include "os_dep.h"

#include <sstream>

using namespace http; 

CHTTPSession::CHTTPSession()
{
	mAuthorization = NULL;
	mConnectionState = eClosed;
}

CHTTPSession::CHTTPSession(const cdstring& host)
{
	mAuthorization = NULL;
	mHost = host;
	mConnectionState = eClosed;
}

CHTTPSession::~CHTTPSession()
{
	delete mAuthorization;
	mAuthorization = NULL;
}

// Do session global headers
void CHTTPSession::WriteHeaderToStream(std::ostream& os, const CHTTPRequestResponse* request) const
{
	// Write User-Agent header matching X-Mailer email header
	os << cHeaderUserAgent << cHeaderDelimiter << CPreferences::sPrefs->GetMailerDetails(false) << net_endl;

	// Write Accept-Encoding for methods that return response bodies
	if (request->MethodHasResponseBody())
	{
		cdstring ae;
#ifdef HAVE_BROTLI
		ae += "br;q=1.0, ";
#endif
#ifdef HAVE_ZSTD
		ae += "zstd;q=0.9, ";
#endif
		ae += "gzip;q=0.8, deflate;q=0.7, identity;q=0.1";
		os << cHeaderAcceptEncoding << cHeaderDelimiter << ae << net_endl;
	}

	// Write Authorization if present
	if (HasAuthorization())
		GetAuthorization()->GenerateAuthorization(os, request);
}

void CHTTPSession::SetHost(const cdstring& host)
{
	if (mHost != host)
	{
		mHost = host;
		
		// Always clear out authorization when host changes
		delete mAuthorization;
		mAuthorization = NULL;
	}
}

void CHTTPSession::NeedConnection()
{
	if (!IsConnectionOpen())
		OpenConnection();
}

void CHTTPSession::OpenConnection()
{
	if (mConnectionState != eOpen)
	{
		timinglog::Scope timing("net", "HTTP connect");
		if (timinglog::Enabled())
			timing.SetDetails(GetTimingLabel().c_str());
		OpenSession();
		mConnectionState = eOpen;
	}
}

namespace
{

// Methods that can be sent again when a reused connection turns out closed
bool IsRepeatable(const char* method)
{
	static const char* const cRepeatable[] = { "GET", "HEAD", "OPTIONS", "PROPFIND", "REPORT", "PUT", "DELETE" };
	for (const char* known : cRepeatable)
	{
		if (::strcmp(method, known) == 0)
			return true;
	}
	return false;
}

// A response whose end is the connection's end: neither a length nor
// chunks, but a body
bool EndsWithConnection(const CHTTPRequestResponse* request)
{
	const uint32_t status = request->GetStatusCode();
	if ((status < 200) || (status == eStatus_NoContent) || (status == eStatus_NotModified) ||
		(::strcmp(request->GetMethod(), "HEAD") == 0))
		return false;
	return !request->GetChunked() && request->GetResponseHeader(cHeaderContentLength).empty();
}

} // namespace

void CHTTPSession::CloseConnection()
{
	if (mConnectionState != eClosed)
	{
		CloseSession();
		mConnectionState = eClosed;
	}
}

void CHTTPSession::SendRequest(CHTTPRequestResponse* request)
{
	// Idle too long: the server may have closed it
	if (IsConnectionOpen() && (std::chrono::steady_clock::now() - mLastUse > cKeepAliveIdle))
		CloseConnection();

	bool retried = false;
	while(true)
	{
		const bool reused = IsConnectionOpen();
		timinglog::Scope timing("net", std::string("HTTP ") + request->GetMethod());
		try
		{
			// First need a connection
			NeedConnection();

			// Now do the connection
			DoRequest(request);
			mLastUse = std::chrono::steady_clock::now();

			if (timinglog::Enabled())
				timing.SetDetails(std::string(GetTimingLabel().c_str()) + "  status " +
					std::to_string(request->GetStatusCode()) + (reused ? "  reused connection" : "  new connection") +
					(retried ? " (again: the reused one was closed)" : ""));

			// Check the final connection state and close if that's what the server wants
			if (request->GetConnectionClose() || EndsWithConnection(request))
				CloseConnection();
			return;
		}
		catch(...)
		{
			CLOG_LOGCATCH(...);

			// The socket closed too (an error leaves it unusable)
			try
			{
				CloseSession();
			}
			catch(...)
			{
				CLOG_LOGCATCH(...);
			}
			mConnectionState = eClosed;

			// A reused connection the server had closed (nothing of the
			// response read): once more on a new one; not when the user stopped it
			bool aborted = false;
			try
			{
				throw;
			}
			catch(CTCPException& ex)
			{
				aborted = (ex.error() == CTCPException::err_TCPAbort);
			}
			catch(...)
			{
			}
			if (reused && !retried && !aborted && (request->GetStatusCode() == eStatus_Unknown) &&
				IsRepeatable(request->GetMethod()))
			{
				if (timinglog::Enabled())
					timing.SetDetails(std::string(GetTimingLabel().c_str()) + "  reused connection closed by the server");
				request->ClearResponse();
				retried = true;
				continue;
			}

			CLOG_LOGRETHROW;
			throw;
		}
	}
}
