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

// A blocking function as a sender (ASYNC-HARMONIZATION-PLAN.md, section 4.4,
// task H2).  Libraries stay synchronous and Mulberry-independent, and take a
// std::stop_token (rule R3); Blocking() runs such a function when the sender
// starts, on the thread it starts on (an IoContext, by starts_on):
//
//   auto read = async::Blocking([key](std::stop_token stop) { return store.Get(key, stop); });
//   mx::starts_on(io.GetScheduler(), std::move(read)) | ...
//
// The receiver's stop token (a scope's, or an operation's) is forwarded to
// the function's std::stop_token.  The sender completes with the function's
// result (set_value(R), or set_value() for void), with its exception
// (set_error), or with set_stopped when stop was requested meanwhile (the
// result is then dropped: stop wins).

#ifndef __BLOCKING__MULBERRY__
#define __BLOCKING__MULBERRY__

#include "MxExecution.h"

#include <exception>
#include <optional>
#include <stop_token>
#include <type_traits>
#include <utility>

namespace mulberry::async
{

// The value completion of a function returning R (set_value_t() for void)
template <class R>
struct BlockingValue
{
	using type = mx::set_value_t(R);
};
template <>
struct BlockingValue<void>
{
	using type = mx::set_value_t();
};

template <class Fn>
class BlockingSender
{
	using Result = std::invoke_result_t<Fn&, std::stop_token>;
	using SetValue = typename BlockingValue<Result>::type;

	template <class Receiver>
	struct Operation
	{
		using operation_state_concept = mx::operation_state_t;

		Fn			mFn;
		Receiver	mReceiver;

		Operation(Fn fn, Receiver receiver) : mFn(std::move(fn)), mReceiver(static_cast<Receiver&&>(receiver)) {}
		Operation(const Operation&) = delete;
		Operation& operator=(const Operation&) = delete;

		// The receiver's stop request, passed on to the function's token
		struct Forward
		{
			std::stop_source* mSource;
			void operator()() noexcept
			{
				mSource->request_stop();
			}
		};

		void start() & noexcept
		{
			std::stop_source source;
			std::exception_ptr error;
			bool stopped = false;
			std::optional<std::conditional_t<std::is_void_v<Result>, bool, Result>> value;
			{
				auto token = mx::get_stop_token(mx::get_env(mReceiver));
				mx::stop_callback_for_t<decltype(token), Forward> link(token, Forward{&source});
				try
				{
					if constexpr (std::is_void_v<Result>)
					{
						mFn(source.get_token());
						value.emplace(true);
					}
					else
						value.emplace(mFn(source.get_token()));
				}
				catch (...)
				{
					error = std::current_exception();
				}
				stopped = source.stop_requested();
			}
			// Completed once the link is gone: the completion may destroy
			// this operation
			if (stopped)
				mx::set_stopped(static_cast<Receiver&&>(mReceiver));
			else if (error)
				mx::set_error(static_cast<Receiver&&>(mReceiver), std::move(error));
			else if constexpr (std::is_void_v<Result>)
				mx::set_value(static_cast<Receiver&&>(mReceiver));
			else
				mx::set_value(static_cast<Receiver&&>(mReceiver), std::move(*value));
		}
	};

public:
	using sender_concept = mx::sender_t;
	using completion_signatures = mx::completion_signatures<SetValue, mx::set_error_t(std::exception_ptr), mx::set_stopped_t()>;

	explicit BlockingSender(Fn fn) : mFn(std::move(fn)) {}

	template <class Receiver>
	Operation<Receiver> connect(Receiver receiver) &&
	{
		return Operation<Receiver>(std::move(mFn), static_cast<Receiver&&>(receiver));
	}
	template <class Receiver>
	Operation<Receiver> connect(Receiver receiver) const&
	{
		return Operation<Receiver>(mFn, static_cast<Receiver&&>(receiver));
	}

private:
	Fn mFn;
};

template <class Fn>
BlockingSender<std::decay_t<Fn>> Blocking(Fn&& fn)
{
	return BlockingSender<std::decay_t<Fn>>(std::forward<Fn>(fn));
}

} // namespace mulberry::async

#endif
