# ADR-0007. Playback worker lifetime

**Status** Accepted

**Each playback session owns its workers and waits for them to finish before
it releases their resources.** A worker can keep running after the user
selects something else.

For example, during a crossfade the previous track still supplies audio
while the next one plays. If the app closes, both workers have to stop
before the engine can unload their decoders.

## Who controls the output?

The [context dispatcher](0002-dispatch-cancellation-and-shutdown.md) runs
playback commands in order. Each track has a worker with its own decoder
and audio buffers. A blocked network read leaves the other workers free to run.

The session checks which worker sent an update before changing the current
selection. It can revoke a worker's permission to write more audio while the
device finishes playing buffers it already accepted. That lets consecutive
tracks share a device without a gap.

## Why give a stream a read-ahead worker?

When a source supports prefetching, the track opens the decoder and fills a
startup reserve. During playback a reader replenishes the same bounded PCM
pool as the output returns slices. The track can keep applying effects and
feeding the device while a filesystem or network read blocks. It joins the
reader before seeking or finishing the track.

Refilling earlier on the track worker would still leave queued samples
stranded during a slow read. Increasing the device queue would move gain
and mixing decisions further ahead of playback. The separate reader costs
one thread per active prefetchable stream and shares the existing pool.

## What if a visualizer falls behind?

The output gives its visualization worker a limited amount of copied audio.
The worker displays the most recent audible window and skips missed frames.
A slow display can miss a brief peak, but it cannot hold up playback by
keeping the decoder's buffers.

Keeping every frame would build up a backlog. Waiting for the display before
returning buffers could leave the decoder with nowhere to put the next block.
The separate worker costs memory and processing time when visualization is active.

## Why wait for every worker?

A single thread would let one slow decoder stall all the others. Detached
workers can make progress independently, but the session cannot tell when
it is safe to release their callbacks.

Each transport or standalone player interrupts and joins all its workers,
including any finishing a crossfade. Each output joins its visualization
worker. Shutdown still depends on providers honoring interruption.

See [mixing and playback controls](../design/musikcore-c-abi-design.md#metadata-and-playback-controls)
and [output timing](../design/musikcore-c-abi-design.md#outputs-and-devices).
