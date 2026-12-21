const { execFileSync } = require('node:child_process');
const { readFileSync } = require('node:fs');

function compare(baseline, current) {
    const errors = [];

    /* addition of a new type, function or enumerator leaves existing callers intact. */
    function check(path, expected, actual) {
        if (actual === undefined) {
            errors.push(path + ' is missing');
        }
        else if (typeof expected === 'object') {
            for (const [key, value] of Object.entries(expected)) {
                check(path ? path + '.' + key : key, value, actual[key]);
            }
        }
        else if (expected !== actual) {
            errors.push(`${path} expected ${expected}, got ${actual}`);
        }
    }

    const { records, ...other } = baseline;
    check('', other, current);
    for (const [name, record] of Object.entries(records)) {
        const actual = current.records[name];
        if (!actual) {
            errors.push(name + ' is missing');
            continue;
        }

        /* ADR-0011 permits optional tails on sized records. even an extra
        field that fits in the old padding would read uninitialized bytes. */
        const { size, ...layout } = record;
        check(name, layout, actual);
        const extensible = record.required_prefix !== undefined;
        if (!extensible || actual.size < size) {
            check(name + '.size', size, actual.size);
        }
        for (const [key, field] of Object.entries(actual.fields)) {
            if (Object.hasOwn(record.fields, key) || record.kind === 'union') {
                continue;
            }
            if (!extensible) {
                errors.push(`${name}.fields.${key} added to a fixed record`);
            }
            else if (field.offset < size) {
                errors.push(`${name}.fields.${key} overlaps previous fields or padding (offset ${field.offset}, minimum ${size})`);
            }
        }
    }
    return errors;
}

if (require.main === module) {
    const [probe, baseline] = process.argv.slice(2);
    const current = JSON.parse(execFileSync(probe, { encoding: 'utf8' }));
    const errors = compare(JSON.parse(readFileSync(baseline, 'utf8')), current);
    if (errors.length) {
        console.error('musikcore ABI differs from ' + baseline);
        console.error(errors.join('\n'));
        process.exitCode = 1;
    }
}

module.exports = { compare };
