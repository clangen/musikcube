const assert = require('node:assert/strict');
const test = require('node:test');
const { compare } = require('./check-abi-layout');
const baseline = require('../baselines/musikcore-abi-64.json');

function changes(edit) {
    const actual = structuredClone(baseline);
    edit(actual);
    return compare(baseline, actual).join('\n');
}

test('report the exact field even if the record size is unchanged', () => {
    const errors = changes(({ records }) => {
        records.mc_audio_format.fields.channels.offset = 0;
        records.mc_audio_format.fields.sample_rate.type = 'float';
        delete records.mc_output_vtable.fields.stop;
    });
    assert.match(errors, /mc_audio_format.fields.channels.offset.*expected 4.*got 0/);
    assert.match(errors, /mc_audio_format.fields.sample_rate.type.*uint32_t.*float/);
    assert.match(errors, /mc_output_vtable.fields.stop.*missing/);
});

test('preserve enum values, callback types and function signatures', () => {
    const errors = changes(({ enums, callbacks, functions }) => {
        enums.mc_result.values.MC_ERROR_BUSY++;
        callbacks.mc_dispatch_fn = 'void MC_CALL(void*)';
        delete functions.mc_context_create;
    });
    assert.match(errors, /mc_result.values.MC_ERROR_BUSY/);
    assert.match(errors, /callbacks.mc_dispatch_fn/);
    assert.match(errors, /functions.mc_context_create.*missing/);
});

test('allow an optional tail only beyond the previous size and with the same alignment and prefix', () => {
    function extend({ records }) {
        const options = records.mc_context_options;
        options.fields.extra = { offset: options.size, size: 8, type: 'uint64_t' };
        options.size += 8;
    }
    assert.equal(changes(extend), '');
    const errors = changes(actual => {
        extend(actual);
        const options = actual.records.mc_context_options;
        options.alignment *= 2;
        options.required_prefix += 4;
        options.fields.extra.offset -= 4;
    });
    assert.match(errors, /mc_context_options.alignment/);
    assert.match(errors, /mc_context_options.required_prefix/);
    assert.match(errors, /mc_context_options.fields.extra.*padding/);
});

test('reject additions to fixed records even when their size stays the same', () => {
    const errors = changes(({ records }) => {
        records.mc_replay_gain_value.fields.extra = { offset: 5, size: 1, type: 'bool' };
        records.mc_string_view.size += 8;
    });
    assert.match(errors, /mc_replay_gain_value.fields.extra/);
    assert.match(errors, /mc_string_view.size/);
});

test('allow a new event payload only within the reserved storage', () => {
    function extend({ records }) {
        records.mc_playback_event_payload.fields.extra = { offset: 0, size: 4, type: 'uint32_t' };
    }
    assert.equal(changes(extend), '');
    const errors = changes(actual => {
        extend(actual);
        const payload = actual.records.mc_playback_event_payload;
        payload.size += 8;
        payload.fields.extra = { offset: 0, size: payload.size, type: 'mc_string_view' };
    });
    assert.match(errors, /mc_playback_event_payload.size/);
});
