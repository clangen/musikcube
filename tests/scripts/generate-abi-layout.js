/* generate a C11 program so the target compiler measures the public headers.
only names and type spellings come from the declarations. */
const fs = require('node:fs');
const path = require('node:path');
const [output, ...headers] = process.argv.slice(2);
const include = path.resolve(__dirname, '../../include/musikcore');
const records = {};
const enums = {};
const constants = [];
const aliases = {};
const callbacks = {};
const functions = {};

/* these entry points accept shorter records. all other sized records
require the current layout until an optional tail is defined. */
const prefixes = {
    mc_context_options: 'sizeof(uint32_t)',
    mc_library_scope: 'sizeof(uint32_t)',
    mc_track_query: 'sizeof(uint32_t)',
    mc_track_search: 'sizeof(uint32_t)',
    mc_related_categories_query: 'offsetof(mc_related_categories_query, name_filter)',
    mc_remote_session_options: 'offsetof(mc_remote_session_options, http_tls_allow_untrusted_certificate)',
    mc_decoder_vtable: 'offsetof(mc_decoder_vtable, get_format)',
    mc_output_vtable: 'offsetof(mc_output_vtable, flush)',
    mc_playback_remote_vtable: 'offsetof(mc_playback_remote_vtable, library_changed)',
    mc_stream_vtable: 'offsetof(mc_stream_vtable, set_seek_pending)',
};

/* recognize the SDK's simple C declarators. reject unfamiliar syntax
instead of silently omitting part of the contract. */
function declarator(value, parameter = false) {
    const match = value.trim().match(/^((?:const )?(?:struct )?\w+\b(?:\s*\*(?:\s*const\b)?)*)\s*(\w+)?(\[\w+\])?$/);
    if (!match || (!parameter && !match[2])) {
        throw new Error('Unsupported C declaration ' + value);
    }
    const [, type, name, array = ''] = match;
    if (/^(?:const )?(?:signed|unsigned|short|long)\b/.test(type)) {
        throw new Error('Expected a fixed-width integer type in ' + value);
    }
    return { name, type: type.replace(/\s*\*\s*/g, '*') + array };
}

function signature(result, parameters) {
    const args = parameters.split(',').map(arg => declarator(arg, true).type);
    return declarator(result, true).type + ' MC_CALL(' + args.join(', ') + ')';
}

function member(value) {
    const pointer = value.match(/^(.+?)\s*\(\s*MC_CALL\s*\*\s*(\w+)\s*\)\s*\((.*)\)$/);
    if (pointer) {
        return { name: pointer[2], type: signature(pointer[1], pointer[3]) };
    }
    return declarator(value);
}

function scan(header) {
    const text = fs.readFileSync(path.join(include, header), 'utf8')
        .replace(/\\\r?\n/g, ' ')
        .replace(/\/\*[\s\S]*?\*\/|\/\/[^\n]*|^[ \t]*#.*$/gm, ' ')
        .replace(/\s+/g, ' ');

    const definitions = /\b(?:typedef )?(struct|union|enum) (?:(mc_\w+) )?(?:MC_ENUM_BASE |: int32_t )?\{([^{}]*)\}\s*(?:mc_\w+)?;/g;
    const remaining = text.replace(definitions, (_, kind, name, body) => {
        if (kind === 'enum') {
            const values = body.split(',').map(v => v.trim()).filter(Boolean).map(value => {
                const item = value.match(/^(MC_\w+)(?:\s*=.*)?$/);
                if (!item) {
                    throw new Error('Unsupported enumerator ' + value);
                }
                return item[1];
            });
            if (name) {
                enums[name] = values;
            }
            else {
                constants.push(...values);
            }
        }
        else if (name) {
            const fields = body.split(';').map(v => v.trim()).filter(Boolean).map(member);
            records[name] = { kind, fields };
        }
        else {
            throw new Error('Unnamed ' + kind + ' in ' + header);
        }
        return ' ';
    });

    const declarations = /\b(typedef |MC_API |MC_PLUGIN_API )([^;{}]+);/g;
    const rest = remaining.replace(declarations, (_, prefix, declaration) => {
        if (prefix === 'typedef ') {
            const { name, type } = member(declaration);
            if (type === 'struct ' + name) {
                return ' '; /* forward declaration or opaque handle */
            }
            const target = type.includes('MC_CALL') ? callbacks : aliases;
            target[name] = type;
        }
        else {
            const fn = declaration.match(/^(.+?)\s*MC_CALL\s+(mc_\w+)\s*\((.*)\)$/);
            if (!fn) {
                throw new Error('Unsupported function ' + declaration);
            }
            functions[fn[2]] = signature(fn[1], fn[3]);
        }
        return ' ';
    });
    if (/\b(?:typedef|MC_CALL|MC_API|MC_PLUGIN_API|struct|union|enum)\b/.test(rest)) {
        throw new Error('Unrecognized ABI declaration in ' + header + ' ' + rest);
    }
}

const source = ['#include <stddef.h>', '#include <stdio.h>'];
for (const header of headers.sort()) {
    scan(header);
    source.push(`#include <musikcore/${header}>`);
}
source.push('', 'int main(void) {');

function print(line, ...args) {
    const format = JSON.stringify(line + '\n');
    source.push(args.length
        ? `    printf(${format}, ${args.join(', ')});`
        : `    fputs(${format}, stdout);`);
}

function each(items, write) {
    items.forEach((item, index) => write(item, index === items.length - 1 ? '' : ','));
}

function values(names, indent) {
    each(names, (name, comma) => print(`${indent}"${name}": %lld${comma}`, `(long long) ${name}`));
}

function layout(name) {
    print('      "size": %zu, "alignment": %zu,', `sizeof(${name})`, `_Alignof(${name})`);
}

print('{');
for (const [key, version] of [['application_abi', 'MC_ABI_VERSION'], ['plugin_abi', 'MC_PLUGIN_ABI_VERSION']]) {
    print(`  "${key}": "%u.%u",`,
        `(unsigned) MC_ABI_VERSION_MAJOR(${version})`,
        `(unsigned) MC_ABI_VERSION_MINOR(${version})`);
}
print('  "pointer_size": %zu,', 'sizeof(void*)');
print('  "records": {');
each(Object.keys(records).sort(), (name, comma) => {
    const { kind, fields } = records[name];
    print(`    "${name}": {`);
    print(`      "kind": "${kind}",`);
    layout(name);
    if (fields[0].name === 'struct_size') {
        print('      "required_prefix": %zu,', prefixes[name] || `sizeof(${name})`);
        if (name === 'mc_track_search') {
            print('      "plugin_required_prefix": %zu,', 'sizeof(mc_track_search)');
        }
    }
    print('      "fields": {');
    each(fields, ({ name: field, type }, suffix) => {
        print(`        "${field}": { "offset": %zu, "size": %zu, "type": "${type}" }${suffix}`,
            `offsetof(${name}, ${field})`, `sizeof(((${name}*) 0)->${field})`);
    });
    print('      }');
    print('    }' + comma);
});
print('  },');
print('  "enums": {');
each(Object.keys(enums).sort(), (name, comma) => {
    print(`    "${name}": {`);
    layout(name);
    print('      "values": {');
    values(enums[name], '        ');
    print('      }');
    print('    }' + comma);
});
print('  },');
print('  "constants": {');
values(constants.sort(), '    ');
print('  },');
each(Object.entries({ aliases, callbacks, functions }), ([key, table], comma) => {
    print(`  "${key}": {`);
    each(Object.keys(table).sort(), (name, suffix) => print(`    "${name}": "${table[name]}"${suffix}`));
    print('  }' + comma);
});
print('}');
source.push('    return fflush(stdout) || ferror(stdout) ? 1 : 0;', '}', '');
fs.writeFileSync(output, source.join('\n'));
