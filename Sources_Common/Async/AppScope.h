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

// The application's async scope (ASYNC-HARMONIZATION-PLAN.md, rule R4, task
// H2): the counting_scope that owns work started for the whole application.
// Shutdown() (MainThread.h) requests stop on it at quit and waits for it.
// Windows and dialogs get scopes of their own later (pattern 6.1).
//
//   mx::spawn(std::move(work), async::AppScope().get_token());
//
// Spawned work must not fail (C++26): handle errors before spawning.

#ifndef __APPSCOPE__MULBERRY__
#define __APPSCOPE__MULBERRY__

#include "MainThread.h"
#include "MxExecution.h"

namespace mulberry::async
{

mx::counting_scope& AppScope();

} // namespace mulberry::async

#endif
