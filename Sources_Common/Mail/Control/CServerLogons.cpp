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

#include "CServerLogons.h"

#include <cctype>
#include <map>

namespace
{

std::map<std::string, unsigned int>&	Counts()
{
	static std::map<std::string, unsigned int> sCounts;
	return sCounts;
}

std::function<void()>&	Waiting(CServerLogons::EWaiting which)
{
	static std::function<void()> sWaiting[CServerLogons::eWaitingCount];
	return sWaiting[which];
}

} // namespace

std::string CServerLogons::Key(const std::string& server)
{
	std::string host = server;
	const std::string::size_type bracket = host.find(']');
	const std::string::size_type colon = host.rfind(':');
	if ((colon != std::string::npos) && ((bracket == std::string::npos) || (colon > bracket)))
		host.erase(colon);
	for (char& c : host)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return host;
}

bool CServerLogons::Take(const std::string& key, bool anyway)
{
	unsigned int& count = Counts()[key];
	if ((count >= cMaxPerServer) && !anyway)
		return false;
	count++;
	return true;
}

void CServerLogons::Give(const std::string& key)
{
	std::map<std::string, unsigned int>::iterator found = Counts().find(key);
	if ((found != Counts().end()) && (found->second > 0))
	{
		if (--found->second == 0)
			Counts().erase(found);
	}
}

void CServerLogons::Wake()
{
	// Copies: a queue's next() may change what is registered
	for (int which = 0; which < eWaitingCount; which++)
	{
		const std::function<void()> next = Waiting(static_cast<EWaiting>(which));
		if (next)
			next();
	}
}

unsigned int CServerLogons::Running(const std::string& key)
{
	std::map<std::string, unsigned int>::const_iterator found = Counts().find(key);
	return (found != Counts().end()) ? found->second : 0;
}

void CServerLogons::SetWaiting(EWaiting which, std::function<void()> next)
{
	Waiting(which) = std::move(next);
}
