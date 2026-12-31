import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';

// Select the same DOM handlers as the C++ preprocessor for each browser build.
const source = readFileSync(process.argv[2] || new URL('../../platform/sdl/knativeinputSDL.cpp', import.meta.url), 'utf8');
const start = source.indexOf('    var capturingMouse =');
const end = source.indexOf('    })());', start);
assert(start >= 0 && end > start);

export function inputHandlers(threaded) {
    return source.slice(start, end).replace(
        /#if !defined\(BOXEDWINE_MULTI_THREADED\)([\s\S]*?)#endif/g,
        (_, body) => body.split('#else')[threaded ? 1 : 0] || '');
}
