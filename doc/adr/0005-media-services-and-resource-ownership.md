# ADR-0005. Media services and resource ownership

**Status** Accepted

**Standalone players, playback and transcoding use the same service to
choose streams and decoders.** Apps can open media with the plugin service
alone. Each caller owns the resources it needs to keep.

For example, a server can decode a file and send the samples straight to
an encoder. A player may need the same samples long after the next read.
Both use the same decoder selection rules, but they keep the samples for
different lengths of time.

## How does the service choose a provider?

1. Choose a stream provider from the URI. Checking support requires no disk
   or network access.
2. Create a handle before opening the stream. Another thread can then
   interrupt the open if the network stalls.
3. Choose the decoder from the open stream's media type or filename extension.
   If the chosen provider fails, report the error. Trying another provider
   could lose bytes already read from a stream that cannot rewind.

Separate implementations could disagree about supported formats or how to
handle a failed read. A provider that needs a child stream uses the same
service and owns that stream.

## Who releases the stream?

In the application API, the app owns an open stream until it successfully
creates a decoder or encoder. The codec then takes ownership. If creation
fails, the app still owns the stream. This keeps the app from closing a
stream while the codec uses it.

Inside the engine, the caller of the plugin API keeps the input alive until
it destroys the decoder. A file encoder receives a writable stream. In
both cases the codec must be destroyed before its stream.

## How long can a caller keep decoded samples?

| Caller | How it uses the samples |
| --- | --- |
| Transcoder | Passes a read-only view of the decoder's temporary output to the encoder before decoding again |
| Playback service | Copies samples into buffers it keeps until the device finishes with them |
| Application | Receives an owned block it can keep through later reads and even after context shutdown |

Copying costs memory and time. It frees the app from tracking when the
decoder reuses its buffer.

## What happens when the app closes a player?

Destroying a standalone player stops its [workers](0007-playback-threading-model.md).
Releasing a handle to the shared playback service leaves playback running.
Independent players have no guarantee of hardware mixing or a shared clock.

The [owning context](0004-runtime-ownership-and-resource-lifetimes.md) stops media
resources before [unloading providers](0006-c-provider-bootstrap-and-unload-lifetime.md).
Retained handles can only see stopped state. Borrowing provider tables
directly would risk calling unloaded code.

See [standalone players](../design/musikcore-c-abi-design.md#explicit-uri-players),
[application media handles](../design/musikcore-c-abi-design.md#advanced-audio-api)
and [plugin streams and decoders](../design/musikcore-c-abi-design.md#streams-and-decoders).
