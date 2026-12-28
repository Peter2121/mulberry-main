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

// The Secret Service API: https://specifications.freedesktop.org/secret-service-spec/
// (version 0.2).  The session is encrypted (task 2.4c): secrets travel on the
// bus as AES ciphertext, and are clear only in this process and the
// provider's.  A "plain" session (tests, and the future preference noted in
// the header) would send them unencrypted on the session bus, readable by
// the user's processes and root.

#include "CSecretServiceStore.h"

#include "CSecretServiceCrypto.h"

#include <dbus/dbus.h>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace
{

const char* const cService = "org.freedesktop.secrets";
const char* const cServicePath = "/org/freedesktop/secrets";
const char* const cServiceInterface = "org.freedesktop.Secret.Service";
const char* const cCollectionInterface = "org.freedesktop.Secret.Collection";
const char* const cItemInterface = "org.freedesktop.Secret.Item";
const char* const cPromptInterface = "org.freedesktop.Secret.Prompt";
const char* const cPropertiesInterface = "org.freedesktop.DBus.Properties";
const char* const cContentType = "text/plain; charset=utf8";

const char* const cTypePassword = "password";
const char* const cTypeRefreshToken = "oauth2-refresh-token";
const char* const cTypeClientSecret = "oauth2-client-secret";
const char* const cTypeStoreMarker = "store-marker";
const char* const cPrefixRefreshToken = "oauth2:";
const char* const cPrefixClientSecret = "oauth2-client-secret:";

// Owns a message
class Message
{
public:
	explicit Message(DBusMessage* message = nullptr) : mMessage(message) {}
	~Message()
	{
		if (mMessage)
			dbus_message_unref(mMessage);
	}
	DBusMessage* get() const
	{
		return mMessage;
	}
	void reset(DBusMessage* message)
	{
		if (mMessage)
			dbus_message_unref(mMessage);
		mMessage = message;
	}

private:
	DBusMessage* mMessage;
	Message(const Message&);
	Message& operator=(const Message&);
};

// Owns a DBusError
class Error
{
public:
	Error()
	{
		dbus_error_init(&mError);
	}
	~Error()
	{
		dbus_error_free(&mError);
	}
	DBusError* operator&()
	{
		return &mError;
	}
	bool IsSet() const
	{
		return dbus_error_is_set(&mError);
	}
	std::string Name() const
	{
		return mError.name ? mError.name : "";
	}
	std::string Text() const
	{
		return std::string(mError.name ? mError.name : "error") + (mError.message ? std::string(": ") +
			mError.message : std::string());
	}

private:
	DBusError mError;
};

bool StartsWith(const std::string& text, const char* prefix)
{
	return text.compare(0, std::strlen(prefix), prefix) == 0;
}

void AppendString(DBusMessageIter* it, const std::string& text)
{
	const char* value = text.c_str();
	dbus_message_iter_append_basic(it, DBUS_TYPE_STRING, &value);
}

void AppendPath(DBusMessageIter* it, const std::string& path)
{
	const char* value = path.c_str();
	dbus_message_iter_append_basic(it, DBUS_TYPE_OBJECT_PATH, &value);
}

void AppendAttributes(DBusMessageIter* it, const CSecretServiceStore::Attributes& attributes)
{
	DBusMessageIter array;
	dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "{ss}", &array);
	for (CSecretServiceStore::Attributes::const_iterator a = attributes.begin(); a != attributes.end(); ++a)
	{
		DBusMessageIter entry;
		dbus_message_iter_open_container(&array, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
		AppendString(&entry, a->first);
		AppendString(&entry, a->second);
		dbus_message_iter_close_container(&array, &entry);
	}
	dbus_message_iter_close_container(it, &array);
}

void AppendPaths(DBusMessageIter* it, const std::vector<std::string>& paths)
{
	DBusMessageIter array;
	dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "o", &array);
	for (const std::string& path : paths)
		AppendPath(&array, path);
	dbus_message_iter_close_container(it, &array);
}

// "ao" at the iterator
void ReadPaths(DBusMessageIter* it, std::vector<std::string>& paths)
{
	if (dbus_message_iter_get_arg_type(it) != DBUS_TYPE_ARRAY)
		return;
	DBusMessageIter array;
	dbus_message_iter_recurse(it, &array);
	while (dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_OBJECT_PATH)
	{
		const char* path = nullptr;
		dbus_message_iter_get_basic(&array, &path);
		paths.push_back(path);
		dbus_message_iter_next(&array);
	}
}

// "ay" at the iterator; false for another type
bool ReadBytes(DBusMessageIter* it, std::vector<unsigned char>& bytes)
{
	bytes.clear();
	if (dbus_message_iter_get_arg_type(it) != DBUS_TYPE_ARRAY)
		return false;
	DBusMessageIter array;
	dbus_message_iter_recurse(it, &array);
	if (dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_INVALID)
		return true;		// empty
	if (dbus_message_iter_get_arg_type(&array) != DBUS_TYPE_BYTE)
		return false;
	const unsigned char* data = nullptr;
	int length = 0;
	dbus_message_iter_get_fixed_array(&array, &data, &length);
	if (data && length > 0)
		bytes.assign(data, data + length);
	return true;
}

// "ay" appended
void AppendBytes(DBusMessageIter* it, const unsigned char* data, size_t length)
{
	DBusMessageIter bytes;
	dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "y", &bytes);
	if (length > 0)
		dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &data, (int) length);
	dbus_message_iter_close_container(it, &bytes);
}

// A string or object path at the iterator
bool ReadText(DBusMessageIter* it, std::string& text)
{
	const int type = dbus_message_iter_get_arg_type(it);
	if (type != DBUS_TYPE_STRING && type != DBUS_TYPE_OBJECT_PATH)
		return false;
	const char* value = nullptr;
	dbus_message_iter_get_basic(it, &value);
	text = value ? value : "";
	return true;
}

// "a{ss}" at the iterator
void ReadAttributeDict(DBusMessageIter* it, CSecretServiceStore::Attributes& attributes)
{
	if (dbus_message_iter_get_arg_type(it) != DBUS_TYPE_ARRAY)
		return;
	DBusMessageIter array;
	dbus_message_iter_recurse(it, &array);
	while (dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_DICT_ENTRY)
	{
		DBusMessageIter entry;
		dbus_message_iter_recurse(&array, &entry);
		std::string name;
		std::string value;
		if (ReadText(&entry, name) && dbus_message_iter_next(&entry) && ReadText(&entry, value))
			attributes[name] = value;
		dbus_message_iter_next(&array);
	}
}

} // namespace

CSecretServiceStore::CSecretServiceStore(const std::string& application)
	: mApplication(application), mCallTimeout(10000), mPromptTimeout(120000),
	  mSessionMode(eSessionEncrypted), mConnection(nullptr), mError(eNone)
{
	// The store may be used from a worker thread (task 2.4b)
	dbus_threads_init_default();
}

CSecretServiceStore::~CSecretServiceStore()
{
	Disconnect();
}

const char* CSecretServiceStore::ErrorName(EError error)
{
	switch (error)
	{
	case eNone:			return "none";
	case eNoBus:		return "no session bus";
	case eNoProvider:	return "no Secret Service provider";
	case eNoCollection:	return "no default collection";
	case eCancelled:	return "cancelled";
	case eTimeout:		return "timeout";
	case eRefused:		return "refused";
	case eFailed:		return "failed";
	}
	return "unknown";
}

bool CSecretServiceStore::Fail(EError error, const std::string& message) const
{
	mError = error;
	mErrorMessage = message;
	return false;
}

void CSecretServiceStore::Disconnect() const
{
	if (mConnection)
	{
		dbus_connection_close(mConnection);
		dbus_connection_unref(mConnection);
		mConnection = nullptr;
	}
	// The provider closes the session when the connection goes
	mSession.clear();
	mAlgorithm.clear();
	mCrypto.reset();
}

// ---------------------------------------------------------------------------
// Keys and attributes
// ---------------------------------------------------------------------------

CSecretServiceStore::Attributes CSecretServiceStore::KeyAttributes(const std::string& key) const
{
	Attributes attributes;
	attributes["application"] = mApplication;
	if (key == secretkeys::StoreMarker)
	{
		attributes["type"] = cTypeStoreMarker;
		return attributes;
	}
	if (StartsWith(key, cPrefixClientSecret) || StartsWith(key, cPrefixRefreshToken))
	{
		const bool secret = StartsWith(key, cPrefixClientSecret);
		const std::string rest = key.substr(std::strlen(secret ? cPrefixClientSecret : cPrefixRefreshToken));
		const size_t colon = rest.find(':');
		if (colon != std::string::npos && colon > 0 && colon + 1 < rest.size())
		{
			attributes["type"] = secret ? cTypeClientSecret : cTypeRefreshToken;
			attributes["provider"] = rest.substr(0, colon);
			attributes[secret ? "client_id" : "user"] = rest.substr(colon + 1);
			return attributes;
		}
	}
	// Passwords: the account's URL ("imaps:user@server"); anything else too
	attributes["type"] = cTypePassword;
	attributes["account"] = key;
	return attributes;
}

std::string CSecretServiceStore::KeyLabel(const std::string& key) const
{
	const Attributes attributes = KeyAttributes(key);
	const std::string& type = attributes.at("type");
	if (type == cTypeStoreMarker)
		return mApplication + ": " + type;
	const std::string subject = type == cTypePassword ? attributes.at("account") :
		type == cTypeRefreshToken ? attributes.at("user") : attributes.at("client_id");
	return mApplication + ": " + type + " \xe2\x80\x93 " + subject;	// en dash
}

std::string CSecretServiceStore::AttributesKey(const Attributes& attributes)
{
	const Attributes::const_iterator type = attributes.find("type");
	if (type == attributes.end())
		return std::string();
	const auto get = [&attributes](const char* name)
	{
		const Attributes::const_iterator found = attributes.find(name);
		return found == attributes.end() ? std::string() : found->second;
	};
	if (type->second == cTypePassword)
		return get("account");
	if (type->second == cTypeStoreMarker)
		return secretkeys::StoreMarker;
	const std::string provider = get("provider");
	if (type->second == cTypeRefreshToken && !provider.empty() && !get("user").empty())
		return cPrefixRefreshToken + provider + ":" + get("user");
	if (type->second == cTypeClientSecret && !provider.empty() && !get("client_id").empty())
		return cPrefixClientSecret + provider + ":" + get("client_id");
	return std::string();
}

// ---------------------------------------------------------------------------
// Connection, session, collection
// ---------------------------------------------------------------------------

namespace
{

// Maps a D-Bus error to the store's
CSecretServiceStore::EError ErrorKind(const std::string& name)
{
	if (name == DBUS_ERROR_SERVICE_UNKNOWN || name == DBUS_ERROR_NAME_HAS_NO_OWNER ||
		name == DBUS_ERROR_SPAWN_SERVICE_NOT_FOUND || name == DBUS_ERROR_SPAWN_EXEC_FAILED ||
		name == DBUS_ERROR_SPAWN_CHILD_EXITED || name == DBUS_ERROR_DISCONNECTED)
		return CSecretServiceStore::eNoProvider;
	if (name == DBUS_ERROR_NO_REPLY || name == DBUS_ERROR_TIMEOUT || name == DBUS_ERROR_TIMED_OUT)
		return CSecretServiceStore::eTimeout;
	return CSecretServiceStore::eFailed;
}

} // namespace

bool CSecretServiceStore::Connect(std::string& collection) const
{
	mError = eNone;
	mErrorMessage.clear();
	if (mConnection && !dbus_connection_get_is_connected(mConnection))
		Disconnect();
	if (!mConnection)
	{
		// A private connection: the signals read while waiting for a prompt
		// are this store's alone
		Error error;
		mConnection = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
		if (!mConnection)
			return Fail(eNoBus, "no session bus (" + error.Text() + ")");
		dbus_connection_set_exit_on_disconnect(mConnection, FALSE);
	}

	// The session; the provider is started by the bus if it is activatable
	if (mSession.empty() && !OpenSession())
		return false;

	// The default collection
	Message call(dbus_message_new_method_call(cService, cServicePath, cServiceInterface, "ReadAlias"));
	DBusMessageIter it;
	dbus_message_iter_init_append(call.get(), &it);
	AppendString(&it, "default");
	Error error;
	Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
	if (!reply.get())
		return Fail(ErrorKind(error.Name()), "ReadAlias: " + error.Text());
	DBusMessageIter result;
	dbus_message_iter_init(reply.get(), &result);
	if (!ReadText(&result, collection) || collection.empty() || collection == "/")
		return Fail(eNoCollection, "the Secret Service provider has no default collection");
	return true;
}

bool CSecretServiceStore::CallOpenSession(const char* algorithm, const std::vector<unsigned char>* input,
	std::vector<unsigned char>& output, std::string& error_name) const
{
	// OpenSession(algorithm, input variant) -> (output variant, session)
	output.clear();
	error_name.clear();
	Message call(dbus_message_new_method_call(cService, cServicePath, cServiceInterface, "OpenSession"));
	DBusMessageIter it;
	dbus_message_iter_init_append(call.get(), &it);
	AppendString(&it, algorithm);
	DBusMessageIter variant;
	dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, input ? "ay" : "s", &variant);
	if (input)
		AppendBytes(&variant, input->data(), input->size());
	else
		AppendString(&variant, "");
	dbus_message_iter_close_container(&it, &variant);

	Error error;
	Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
	if (!reply.get())
	{
		error_name = error.Name();
		const EError kind = ErrorKind(error.Name());
		return Fail(kind, kind == eNoProvider ? "no Secret Service provider on the session bus (" +
			error.Text() + ")" : "OpenSession: " + error.Text());
	}
	DBusMessageIter result;
	dbus_message_iter_init(reply.get(), &result);
	if (input)
	{
		DBusMessageIter answer;
		if (dbus_message_iter_get_arg_type(&result) != DBUS_TYPE_VARIANT)
			return Fail(eFailed, "OpenSession: unexpected answer");
		dbus_message_iter_recurse(&result, &answer);
		if (!ReadBytes(&answer, output) || output.empty())
			return Fail(eFailed, "OpenSession: no public key in the answer");
	}
	dbus_message_iter_next(&result);
	if (!ReadText(&result, mSession) || mSession.empty() || mSession == "/")
	{
		mSession.clear();
		return Fail(eFailed, "OpenSession: no session in the answer");
	}
	return true;
}

bool CSecretServiceStore::OpenSession() const
{
	mAlgorithm.clear();
	mCrypto.reset();

	// Encrypted first
	if (mSessionMode != eSessionPlain)
	{
		std::unique_ptr<CSecretServiceCrypto> crypto(new CSecretServiceCrypto);
		std::vector<unsigned char> mine;
		std::vector<unsigned char> theirs;
		std::string error_name;
		if (!crypto->Start(mine))
			return Fail(eFailed, "encrypted session: " + crypto->GetError());
		if (CallOpenSession(CSecretServiceCrypto::cAlgorithm, &mine, theirs, error_name))
		{
			if (!crypto->Finish(theirs))
			{
				// The provider's session is closed with the connection
				Disconnect();
				return Fail(eFailed, "encrypted session: " + crypto->GetError());
			}
			mCrypto.swap(crypto);
			mAlgorithm = CSecretServiceCrypto::cAlgorithm;
			return true;
		}
		if (error_name != DBUS_ERROR_NOT_SUPPORTED)
			return false;
		if (mSessionMode == eSessionEncrypted)
			return Fail(eFailed, "the Secret Service provider does not support encrypted sessions (" +
				mErrorMessage + "), and plain sessions are refused");
		mError = eNone;
		mErrorMessage.clear();
	}

	// Plain
	std::vector<unsigned char> none;
	std::string error_name;
	if (!CallOpenSession("plain", nullptr, none, error_name))
		return false;
	mAlgorithm = "plain";
	return true;
}

bool CSecretServiceStore::IsAvailable()
{
	std::string collection;
	return Connect(collection);
}

// ---------------------------------------------------------------------------
// Locking and prompts
// ---------------------------------------------------------------------------

bool CSecretServiceStore::WaitForPrompt(const std::string& prompt, std::stop_token stop) const
{
	const std::string rule = "type='signal',interface='" + std::string(cPromptInterface) +
		"',member='Completed',path='" + prompt + "'";
	Error error;
	dbus_bus_add_match(mConnection, rule.c_str(), &error);
	if (error.IsSet())
		return Fail(ErrorKind(error.Name()), "prompt: " + error.Text());

	// The match is removed whatever the outcome
	const auto finish = [this, &rule]()
	{
		dbus_bus_remove_match(mConnection, rule.c_str(), nullptr);
	};
	const auto dismiss = [this, &prompt]()
	{
		Message call(dbus_message_new_method_call(cService, prompt.c_str(), cPromptInterface, "Dismiss"));
		dbus_connection_send(mConnection, call.get(), nullptr);
		dbus_connection_flush(mConnection);
	};

	// The provider shows its window ("" : no parent window)
	{
		Message call(dbus_message_new_method_call(cService, prompt.c_str(), cPromptInterface, "Prompt"));
		DBusMessageIter it;
		dbus_message_iter_init_append(call.get(), &it);
		AppendString(&it, "");
		Error call_error;
		Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &call_error));
		if (!reply.get())
		{
			finish();
			return Fail(ErrorKind(call_error.Name()), "prompt: " + call_error.Text());
		}
	}

	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(mPromptTimeout);
	while (std::chrono::steady_clock::now() < deadline)
	{
		if (stop.stop_requested())
		{
			dismiss();
			finish();
			return Fail(eCancelled, "cancelled");
		}
		if (!dbus_connection_read_write(mConnection, 100))
		{
			finish();
			return Fail(eNoProvider, "the session bus closed the connection");
		}
		while (DBusMessage* raw = dbus_connection_pop_message(mConnection))
		{
			Message message(raw);
			if (!dbus_message_is_signal(raw, cPromptInterface, "Completed") ||
				std::strcmp(dbus_message_get_path(raw) ? dbus_message_get_path(raw) : "", prompt.c_str()) != 0)
				continue;
			DBusMessageIter it;
			dbus_bool_t dismissed = TRUE;
			if (dbus_message_iter_init(raw, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_BOOLEAN)
				dbus_message_iter_get_basic(&it, &dismissed);
			finish();
			if (dismissed)
				return Fail(eCancelled, "the keyring's prompt was dismissed");
			return true;
		}
	}
	dismiss();
	finish();
	return Fail(eTimeout, "no answer at the keyring's prompt in time");
}

bool CSecretServiceStore::Unlock(const std::vector<std::string>& objects, std::stop_token stop) const
{
	Message call(dbus_message_new_method_call(cService, cServicePath, cServiceInterface, "Unlock"));
	DBusMessageIter it;
	dbus_message_iter_init_append(call.get(), &it);
	AppendPaths(&it, objects);
	Error error;
	Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
	if (!reply.get())
		return Fail(ErrorKind(error.Name()), "Unlock: " + error.Text());
	DBusMessageIter result;
	dbus_message_iter_init(reply.get(), &result);
	dbus_message_iter_next(&result);		// the objects already unlocked
	std::string prompt;
	if (!ReadText(&result, prompt))
		return Fail(eFailed, "Unlock: unexpected answer");
	return prompt.empty() || prompt == "/" || WaitForPrompt(prompt, stop);
}

bool CSecretServiceStore::UnlockCollection(const std::string& collection, std::stop_token stop) const
{
	bool locked = false;
	return ReadLocked(collection, locked) && (!locked || Unlock(std::vector<std::string>(1, collection), stop));
}

bool CSecretServiceStore::ReadLocked(const std::string& collection, bool& is_locked) const
{
	// Properties.Get(Collection, "Locked")
	Message call(dbus_message_new_method_call(cService, collection.c_str(), cPropertiesInterface, "Get"));
	DBusMessageIter it;
	dbus_message_iter_init_append(call.get(), &it);
	AppendString(&it, cCollectionInterface);
	AppendString(&it, "Locked");
	Error error;
	Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
	if (!reply.get())
		return Fail(ErrorKind(error.Name()), "Locked: " + error.Text());
	DBusMessageIter result;
	DBusMessageIter variant;
	dbus_bool_t locked = FALSE;
	dbus_message_iter_init(reply.get(), &result);
	if (dbus_message_iter_get_arg_type(&result) == DBUS_TYPE_VARIANT)
	{
		dbus_message_iter_recurse(&result, &variant);
		if (dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_BOOLEAN)
			dbus_message_iter_get_basic(&variant, &locked);
	}
	is_locked = locked;
	return true;
}

bool CSecretServiceStore::IsLocked(bool& locked)
{
	locked = false;
	std::string collection;
	return Connect(collection) && ReadLocked(collection, locked);
}

bool CSecretServiceStore::UnlockKeyring(std::stop_token stop)
{
	std::string collection;
	if (!Connect(collection) || !UnlockCollection(collection, stop))
		return false;
	bool locked = false;
	if (!ReadLocked(collection, locked))
		return false;
	return !locked || Fail(eFailed, "the keyring is still locked");
}

// ---------------------------------------------------------------------------
// Items
// ---------------------------------------------------------------------------

bool CSecretServiceStore::FindItems(const Attributes& attributes, std::vector<std::string>& items, std::stop_token stop) const
{
	items.clear();
	std::string collection;
	if (!Connect(collection) || !UnlockCollection(collection, stop))
		return false;
	Message call(dbus_message_new_method_call(cService, collection.c_str(), cCollectionInterface, "SearchItems"));
	DBusMessageIter it;
	dbus_message_iter_init_append(call.get(), &it);
	AppendAttributes(&it, attributes);
	Error error;
	Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
	if (!reply.get())
		return Fail(ErrorKind(error.Name()), "SearchItems: " + error.Text());
	DBusMessageIter result;
	dbus_message_iter_init(reply.get(), &result);
	ReadPaths(&result, items);
	return true;
}

bool CSecretServiceStore::ReadSecret(const std::string& item, std::string& value, std::stop_token stop) const
{
	for (int attempt = 0; attempt < 2; ++attempt)
	{
		Message call(dbus_message_new_method_call(cService, item.c_str(), cItemInterface, "GetSecret"));
		DBusMessageIter it;
		dbus_message_iter_init_append(call.get(), &it);
		AppendPath(&it, mSession);
		Error error;
		Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
		if (!reply.get())
		{
			// An item locked on its own: unlocked (with a prompt), then read
			if (attempt == 0 && error.Name() == "org.freedesktop.Secret.Error.IsLocked")
			{
				if (!Unlock(std::vector<std::string>(1, item), stop))
					return false;
				continue;
			}
			return Fail(ErrorKind(error.Name()), "GetSecret: " + error.Text());
		}
		// (oayays): session, parameters (the IV when encrypted), value,
		// content type
		DBusMessageIter result;
		DBusMessageIter secret;
		dbus_message_iter_init(reply.get(), &result);
		if (dbus_message_iter_get_arg_type(&result) != DBUS_TYPE_STRUCT)
			return Fail(eFailed, "GetSecret: unexpected answer");
		dbus_message_iter_recurse(&result, &secret);
		dbus_message_iter_next(&secret);
		std::vector<unsigned char> parameters;
		std::vector<unsigned char> bytes;
		if (!ReadBytes(&secret, parameters) || !dbus_message_iter_next(&secret) || !ReadBytes(&secret, bytes))
			return Fail(eFailed, "GetSecret: unexpected answer");
		if (mCrypto)
		{
			if (!mCrypto->Decrypt(parameters, bytes, value))
				return Fail(eFailed, "GetSecret: " + mCrypto->GetError());
			return true;
		}
		Wipe(value);
		value.assign(bytes.begin(), bytes.end());
		std::fill(bytes.begin(), bytes.end(), 0);
		return true;
	}
	return Fail(eFailed, "GetSecret: still locked");
}

bool CSecretServiceStore::ReadAttributes(const std::string& item, Attributes& attributes) const
{
	Message call(dbus_message_new_method_call(cService, item.c_str(), cPropertiesInterface, "Get"));
	DBusMessageIter it;
	dbus_message_iter_init_append(call.get(), &it);
	AppendString(&it, cItemInterface);
	AppendString(&it, "Attributes");
	Error error;
	Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
	if (!reply.get())
		return Fail(ErrorKind(error.Name()), "Attributes: " + error.Text());
	DBusMessageIter result;
	DBusMessageIter variant;
	dbus_message_iter_init(reply.get(), &result);
	if (dbus_message_iter_get_arg_type(&result) != DBUS_TYPE_VARIANT)
		return Fail(eFailed, "Attributes: unexpected answer");
	dbus_message_iter_recurse(&result, &variant);
	ReadAttributeDict(&variant, attributes);
	return true;
}

bool CSecretServiceStore::Get(const std::string& key, std::string& value) const
{
	return Get(key, value, std::stop_token());
}

bool CSecretServiceStore::Set(const std::string& key, const std::string& value)
{
	return Set(key, value, std::stop_token());
}

bool CSecretServiceStore::Remove(const std::string& key)
{
	return Remove(key, std::stop_token());
}

bool CSecretServiceStore::Get(const std::string& key, std::string& value, std::stop_token stop) const
{
	std::vector<std::string> items;
	if (!FindItems(KeyAttributes(key), items, stop))
		return false;
	if (items.empty())
		return false;		// not found: mError stays eNone
	return ReadSecret(items.front(), value, stop);
}

bool CSecretServiceStore::Set(const std::string& key, const std::string& value, std::stop_token stop)
{
	if (!IsValidSecret(key, value))
		return Fail(eRefused, "empty key or value, or a line break");
	const Attributes attributes = KeyAttributes(key);
	std::vector<std::string> items;
	if (!FindItems(attributes, items, stop))
		return false;

	// Unchanged: nothing written (as the application keyring)
	if (items.size() == 1)
	{
		std::string stored;
		const bool same = ReadSecret(items.front(), stored, stop) && stored == value;
		Wipe(stored);
		if (same)
			return true;
	}

	std::string collection;
	if (!Connect(collection))
		return false;
	Message call(dbus_message_new_method_call(cService, collection.c_str(), cCollectionInterface, "CreateItem"));
	DBusMessageIter it;
	dbus_message_iter_init_append(call.get(), &it);

	// Properties: label and attributes
	DBusMessageIter properties;
	dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &properties);
	{
		DBusMessageIter entry;
		DBusMessageIter variant;
		dbus_message_iter_open_container(&properties, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
		AppendString(&entry, "org.freedesktop.Secret.Item.Label");
		dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant);
		AppendString(&variant, KeyLabel(key));
		dbus_message_iter_close_container(&entry, &variant);
		dbus_message_iter_close_container(&properties, &entry);

		dbus_message_iter_open_container(&properties, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
		AppendString(&entry, "org.freedesktop.Secret.Item.Attributes");
		dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a{ss}", &variant);
		AppendAttributes(&variant, attributes);
		dbus_message_iter_close_container(&entry, &variant);
		dbus_message_iter_close_container(&properties, &entry);
	}
	dbus_message_iter_close_container(&it, &properties);

	// The secret: (session, parameters, value, content type); encrypted, the
	// parameters are the IV
	std::vector<unsigned char> iv;
	std::vector<unsigned char> cipher;
	if (mCrypto && !mCrypto->Encrypt(value, iv, cipher))
		return Fail(eFailed, "CreateItem: " + mCrypto->GetError());
	DBusMessageIter secret;
	dbus_message_iter_open_container(&it, DBUS_TYPE_STRUCT, nullptr, &secret);
	AppendPath(&secret, mSession);
	AppendBytes(&secret, iv.data(), iv.size());
	if (mCrypto)
		AppendBytes(&secret, cipher.data(), cipher.size());
	else
		AppendBytes(&secret, reinterpret_cast<const unsigned char*>(value.data()), value.size());
	AppendString(&secret, cContentType);
	dbus_message_iter_close_container(&it, &secret);

	const dbus_bool_t replace = TRUE;
	dbus_message_iter_append_basic(&it, DBUS_TYPE_BOOLEAN, &replace);

	Error error;
	Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
	if (!reply.get())
		return Fail(ErrorKind(error.Name()), "CreateItem: " + error.Text());
	DBusMessageIter result;
	std::string item;
	std::string prompt;
	dbus_message_iter_init(reply.get(), &result);
	ReadText(&result, item);
	dbus_message_iter_next(&result);
	ReadText(&result, prompt);
	if (!prompt.empty() && prompt != "/" && !WaitForPrompt(prompt, stop))
		return false;

	// A provider that ignores "replace": only the new item stays
	if (!item.empty() && item != "/")
	{
		std::vector<std::string> all;
		if (FindItems(attributes, all, stop))
			for (const std::string& other : all)
				if (other != item)
				{
					Message remove(dbus_message_new_method_call(cService, other.c_str(), cItemInterface, "Delete"));
					Message answer(dbus_connection_send_with_reply_and_block(mConnection, remove.get(), mCallTimeout,
						nullptr));
				}
	}
	mError = eNone;
	mErrorMessage.clear();
	return true;
}

bool CSecretServiceStore::Remove(const std::string& key, std::stop_token stop)
{
	std::vector<std::string> items;
	if (!FindItems(KeyAttributes(key), items, stop))
		return false;
	for (const std::string& item : items)
	{
		Message call(dbus_message_new_method_call(cService, item.c_str(), cItemInterface, "Delete"));
		Error error;
		Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
		if (!reply.get())
			return Fail(ErrorKind(error.Name()), "Delete: " + error.Text());
		DBusMessageIter result;
		std::string prompt;
		dbus_message_iter_init(reply.get(), &result);
		ReadText(&result, prompt);
		if (!prompt.empty() && prompt != "/" && !WaitForPrompt(prompt, stop))
			return false;
	}
	return true;
}

bool CSecretServiceStore::Exists(const std::string& key, bool& found)
{
	// The service's SearchItems: unlocked and locked items, nothing unlocked
	found = false;
	std::string collection;
	if (!Connect(collection))
		return false;
	Message call(dbus_message_new_method_call(cService, cServicePath, cServiceInterface, "SearchItems"));
	DBusMessageIter it;
	dbus_message_iter_init_append(call.get(), &it);
	AppendAttributes(&it, KeyAttributes(key));
	Error error;
	Message reply(dbus_connection_send_with_reply_and_block(mConnection, call.get(), mCallTimeout, &error));
	if (!reply.get())
		return Fail(ErrorKind(error.Name()), "SearchItems: " + error.Text());
	DBusMessageIter result;
	std::vector<std::string> unlocked;
	std::vector<std::string> locked;
	dbus_message_iter_init(reply.get(), &result);
	ReadPaths(&result, unlocked);
	if (dbus_message_iter_next(&result))
		ReadPaths(&result, locked);
	found = !unlocked.empty() || !locked.empty();
	return true;
}

bool CSecretServiceStore::ListKeys(std::vector<std::string>& keys, std::stop_token stop)
{
	keys.clear();
	Attributes mine;
	mine["application"] = mApplication;
	std::vector<std::string> items;
	if (!FindItems(mine, items, stop))
		return false;
	for (const std::string& item : items)
	{
		Attributes attributes;
		if (!ReadAttributes(item, attributes))
			return false;
		const std::string key = AttributesKey(attributes);
		if (!key.empty())
			keys.push_back(key);
	}
	return true;
}
