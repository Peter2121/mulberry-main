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
	CCalendarStoreWebcal.cpp

	Author:
	Description:	maintains state for a publish/subscribe webcal
*/

#include "CCalendarStoreWebcal.h"

#include "CCalendarStoreXML.h"
#include "CPasswordManager.h"
#include "CSecretForms.h"

#include "XMLDocument.h"
#include "XMLNode.h"
#include "XMLObject.h"

#include <sodium.h>

#include <cstdio>
#include <cstring>

using namespace calstore;

// A subscription's address may itself be the secret (a "secret address"
// calendar: the path is the capability), and nothing tells it from a public
// one: every address is kept in the keyring when there is one (OAUTH2-PLAN.md,
// task 2.9e), the calendar's file holding "keyring:<key>"; without a keyring
// (declined at start, task 2.6: secrets only in memory) the address stays in
// the file, as before, or the subscription would be lost at every restart.
// An older version reading a moved file finds no address.
namespace
{

const char* const cKeyringReference = "keyring:";

// "webcal-url:<32 hexadecimal digits>"
cdstring NewKeyringKey()
{
	unsigned char random[16];
	::randombytes_buf(random, sizeof(random));
	char hex[sizeof(random) * 2 + 1];
	for (size_t i = 0; i < sizeof(random); ++i)
		std::snprintf(hex + 2 * i, 3, "%02x", random[i]);
	return cdstring("webcal-url:") + hex;
}

} // namespace

void CCalendarStoreWebcal::SetURL(const cdstring& url)
{
	mURL = url;
	secretforms::Remember(url);		// never written in the preferences (task 2.9a)
}

void CCalendarStoreWebcal::WriteXML(xmllib::XMLDocument* doc, xmllib::XMLNode* parent) const
{
	// Create new node
	xmllib::XMLNode* xmlnode = new xmllib::XMLNode(doc, parent, cXMLElement_webcal);

	// The address in the keyring, the file holding where (see above)
	cdstring written = mURL;
	CPasswordManager* manager = CPasswordManager::GetManager();
	if (!mURL.empty() && CPasswordManager::KeyringInUse() && manager != NULL)
	{
		if (mKeyringKey.empty())
			mKeyringKey = NewKeyringKey();
		if (manager->SetSecret(mKeyringKey, mURL))
			written = cdstring(cKeyringReference) + mKeyringKey;
	}
	xmllib::XMLObject::WriteValue(doc, xmlnode, cXMLElement_webcal_url, written);
	
	xmllib::XMLObject::WriteValue(doc, xmlnode, cXMLElement_webcal_refresh, mPeriodicRefresh);
	
	xmllib::XMLObject::WriteValue(doc, xmlnode, cXMLElement_webcal_interval, mRefreshInterval);
	
	xmllib::XMLObject::WriteValue(doc, xmlnode, cXMLElement_webcal_autopublish, mAutoPublish);
	
	xmllib::XMLObject::WriteValue(doc, xmlnode, cXMLElement_webcal_readonly, mReadOnly);
}

void CCalendarStoreWebcal::ReadXML(const xmllib::XMLNode* xmlnode)
{
	// Must have right type of node
	if (!xmlnode->CompareFullName(cXMLElement_webcal))
		return;
	
	// Get child nodes
	
	cdstring url;
	xmllib::XMLObject::ReadValue(xmlnode, cXMLElement_webcal_url, url);
	const size_t reference = ::strlen(cKeyringReference);
	if (::strncmp(url.c_str(), cKeyringReference, reference) == 0)
	{
		// Kept in the keyring (task 2.9e)
		mKeyringKey = url.c_str() + reference;
		mURL = cdstring::null_str;
		CPasswordManager* manager = CPasswordManager::GetManager();
		cdstring kept;
		if (manager != NULL && manager->GetSecret(mKeyringKey, kept))
			mURL = kept;
		else
			std::fprintf(stderr, "Calendar subscription: its address is not in the keyring (%s)\n", mKeyringKey.c_str());
	}
	else
	{
		// In the file (written before, or without a keyring): moved at the
		// next write when there is a keyring
		mURL = url;
		secretforms::Remember(url);
	}
	
	xmllib::XMLObject::ReadValue(xmlnode, cXMLElement_webcal_refresh, mPeriodicRefresh);
	
	xmllib::XMLObject::ReadValue(xmlnode, cXMLElement_webcal_interval, mRefreshInterval);
	
	xmllib::XMLObject::ReadValue(xmlnode, cXMLElement_webcal_autopublish, mAutoPublish);
	
	xmllib::XMLObject::ReadValue(xmlnode, cXMLElement_webcal_readonly, mReadOnly);
}
