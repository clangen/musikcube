//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////
#pragma once

#include <string>
#include <vector>
#include <functional>
#include <cstdint>
#include <limits>

#include <musikcore/library/IQuery.h>
#include <musikcore/subscriptions.hpp>
#include <musikcore/message.hpp>

namespace musik { namespace core {

    class Indexer;

    static size_t kWaitIndefinite = std::numeric_limits<size_t>::max();

    /* owns the local library or remote connection and schedules its typed queries. */
    class LibraryService {
    public:
        using Shared = std::shared_ptr<LibraryService>;
        using QueryPtr = std::shared_ptr<musik::core::db::IQuery>;
        using Callback = std::function<void(QueryPtr)>;

        enum class Scope { Shared, Context };

        enum class Type : int { Local = 1, Remote = 2 };

        enum class ConnectionState : int { Disconnected = 0, Connected = 1, Connecting = 2, AuthenticationFailure = 3 };

        class IResourceLocator {
        public:
            virtual std::string GetTrackUri(int64_t trackId, const std::string& originalUri) = 0;
        };

        api::Subscriptions<musik::core::db::IQuery*> QueryCompleted;
        api::Subscriptions<ConnectionState> ConnectionStateChanged;
        api::Subscriptions<int, int64_t> LibraryChanged;

        virtual ~LibraryService() {}

        /* true means the service accepted the query. inspect its status for the execution outcome. */
        virtual bool Enqueue(QueryPtr query, Callback cb = Callback()) = 0;
        virtual bool EnqueueAndWait(QueryPtr query, size_t timeoutMs = kWaitIndefinite, Callback cb = Callback()) = 0;
        virtual musik::core::Indexer* Indexer() = 0;
        /* immutable provider descriptions survive indexer shutdown. */
        virtual std::vector<std::pair<int32_t, std::string>> Sources() const { return {}; }
        virtual int Id() = 0;
        virtual const std::string& Name() = 0;

        bool AcceptsQueue(const runtime::IMessageQueue& queue) const {
            return this->scope == Scope::Shared || this->messageQueue == &queue;
        }

        void Broadcast(runtime::IMessagePtr event) {
            /* a remote write reply also reaches this path. only the server's
            broadcast should notify observers, including the client that wrote it. */
            if (this->GetType() == Type::Local) {
                this->LibraryChanged.Publish(event->Type(), event->UserData1());
            }
            if (this->messageQueue) {
                this->messageQueue->Broadcast(std::move(event));
            }
        }

        virtual IResourceLocator& GetResourceLocator() = 0;
        virtual bool IsConfigured() = 0;
        virtual ConnectionState GetConnectionState() const = 0;
        virtual Type GetType() const = 0;
        virtual void Close() = 0;

    protected:
        LibraryService(runtime::IMessageQueue* messageQueue, Scope scope)
        : messageQueue(messageQueue), scope(scope)
        {}

        runtime::IMessageQueue* const messageQueue;

    private:
        const Scope scope;
    };


}}
