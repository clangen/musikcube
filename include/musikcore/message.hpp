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

#include <cstdint>
#include <memory>

namespace musik { namespace core { namespace runtime {

    class IMessageTarget;

    class IMessage {
    public:
        virtual ~IMessage() { }
        virtual IMessageTarget* Target() = 0;
        virtual int Type() = 0;
        virtual int64_t UserData1() = 0;
        virtual int64_t UserData2() = 0;
    };

    typedef std::shared_ptr<IMessage> IMessagePtr;

    class IMessageTarget {
    public:
        virtual ~IMessageTarget() { }
        virtual void ProcessMessage(IMessage& message) = 0;
    };

    typedef std::shared_ptr<IMessageTarget> IMessageTargetPtr;

    class IMessageQueue {
    public:
        virtual ~IMessageQueue() { }
        virtual void Post(IMessagePtr message, int64_t delayMs = 0) = 0;
        virtual int Remove(IMessageTarget* target, int type = -1) = 0;
        virtual void Broadcast(IMessagePtr message, int64_t delayMs = 0) = 0;
        virtual bool Contains(IMessageTarget* target, int type = -1) = 0;
        virtual void Debounce(IMessagePtr message, int64_t delayMs = 0) = 0;
        virtual void Register(IMessageTarget* target) = 0;
        virtual void Unregister(IMessageTarget* target) = 0;
        virtual void RegisterForBroadcasts(IMessageTargetPtr target) = 0;
        virtual void UnregisterForBroadcasts(IMessageTarget* target) = 0;
        virtual void WaitAndDispatch(int64_t timeoutMillis = -1) = 0;
        virtual void Dispatch() = 0;
    };

    /* a targeted or broadcast message with a type and two integer payloads.
       derive from this class when a message needs to own additional data. */
    class Message : public IMessage {
    public:
        static IMessagePtr Create(
            IMessageTarget* target,
            int messageType,
            int64_t data1 = 0,
            int64_t data2 = 0)
        {
            return IMessagePtr(new Message(target, messageType, data1, data2));
        }

        IMessageTarget* Target() override { return this->target; }
        int Type() override { return this->messageType; }
        int64_t UserData1() override { return this->data1; }
        int64_t UserData2() override { return this->data2; }

    protected:
        Message(IMessageTarget* target, int messageType, int64_t data1, int64_t data2)
            : target(target), messageType(messageType), data1(data1), data2(data2)
        {
        }

    private:
        IMessageTarget* target;
        int messageType;
        int64_t data1;
        int64_t data2;
    };

} } }
