"""Derive a private full-packet AVX2 renderer from tracked production C.

Production sources are unchanged. The shared arithmetic emitter remains
the authority for operations and register allocation. Strict replacements
fail when its structure changes instead of maintaining stale generated C.
"""
from pathlib import Path
import hashlib
import io
import json
import re
import shutil
import subprocess
import sys
import tarfile

repo = Path(__file__).resolve().parents[2]
experiment = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
root.mkdir(exist_ok=True, parents=True)
parent = root / 'parent-source'
candidate = root / 'candidate-source'
assert not parent.exists() and not candidate.exists(), 'Use a fresh evidence directory'
commit = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=repo, text=True).strip()
archive = subprocess.check_output(['git', 'archive', commit], cwd=repo)
parent.mkdir()
with tarfile.open(fileobj=io.BytesIO(archive), mode='r:') as tree:
    tree.extractall(parent, filter='data')
shutil.copytree(parent, candidate)

def replace(path, old, new):
    p = candidate / path
    source = p.read_text()
    assert source.count(old) == 1, (path, old)
    p.write_text(source.replace(old, new))

original = (parent / 'src/shader/prog_kernel_x64.dasc').read_text()
body = original[original.index('static GLboolean\nkernel_x64_emit_range'):
                original.index('/* Unlike spatial lanes')]
body = body.replace('kernel_x64_emit_range', 'span8_emit_range')
body = body.replace('kernel_x64_load(Dst, ', 'span8_load(Dst, k, ')
body = body.replace('kernel_x64_span_inputs(Dst, k, label_base + 3 * k->count, 4);',
                    'span8_inputs(Dst, k, label_base + 3 * k->count);')
# Uniform guards retain the narrow bank. All generated vector scratch
# accesses belong to the separate eight-lane bank after the narrow bank.
body = re.sub(r'\[rax \+ ([^\]\n]+) \* 16\](?=, xmm)',
              r'[rax + k->count * 16 + \1 * 32]', body)
body = body.replace('movups xmm0, [rax + id * 16]',
                    'movups xmm0, [rax + k->count * 16 + id * 32]')
start = body.index('            | mov rdi, rax\n')
end = body.index('            | pop rax\n', start)
body = body[:start] + '''            {
                const GLuint a = n->src[0], b = n->src[1];
                const GLboolean va = !span8_scalar(k, a), vb = !span8_scalar(k, b);
                const GLuint oa = va ? k->count * 16 + a * 32 : a * 16;
                const GLuint ob = vb ? k->count * 16 + b * 32 : b * 16;
                | lea rdi, [rax + k->count * 16 + id * 32]
                | lea rsi, [rax + oa]
                | lea rdx, [rax + ob]
                | mov ecx, va
                | mov r8d, vb
                | mov64 r11, (uintptr_t) &span8_pow
                | vzeroupper
                | call r11
            }
''' + body[end:]
start = body.index('        kernel_x64_transpose(Dst);')
end = body.index('    }\n    if (vertex)', start)
body = body[:start] + '        span8_store(Dst);\n' + body[end:]
body = body.replace('    | ret\n', '    | vzeroupper\n    | ret\n')
# Vertex and ordinary-fragment branches are unreachable for this entry;
# remove them before mechanical instruction-width conversion.
start = body.index('    if (fragment)\n')
end = body.index('    if (span) {', start)
body = body[:start] + body[end:]
start = body.index('    if (vertex) {', body.index('span8_inputs('))
end = body.index('    | mov edx, 0x3f800000', start)
body = body[:start] + body[end:]
start = body.index('    if (vertex) {', body.index('span8_store('))
end = body.index('    | vzeroupper', start)
body = body[:start] + body[end:]
three = {'addps', 'subps', 'mulps', 'divps', 'minps', 'maxps', 'xorps',
         'andps', 'andnps', 'orps', 'cmpps', 'shufps'}
two = {'movaps', 'movups', 'sqrtps', 'cvttps2dq', 'cvtdq2ps'}
lines = []
for line in body.splitlines():
    match = re.match(r'(\s*\|\s*)(\w+)\s+(.*)', line)
    if not match or 'xmm' not in match[3]:
        lines.append(line)
        continue
    prefix, op, operands = match.groups()
    if op == 'movd':
        lines.append(prefix + 'vmovd ' + operands)
    elif op == 'pshufd':
        target = operands.split(',')[0].strip()
        lines.append(prefix + 'vpbroadcastd ' + target.replace('xmm', 'ymm') + ', ' + target)
    elif op in three:
        operands = operands.replace('xmm', 'ymm')
        lines.append(prefix + 'v' + op + ' ' + operands.split(',', 1)[0] + ',' + operands)
    elif op in two:
        lines.append(prefix + 'v' + op + ' ' + operands.replace('xmm', 'ymm'))
    else:
        raise ValueError('Unconverted instruction: ' + line)
wide = '''/* Generated experiment: derive shader arithmetic from the existing
 * four-lane emitter. Uniform values and facing stay in its narrow bank;
 * input vectors, spills and results occupy private eight-lane storage. */
static GLboolean
span8_scalar(const struct mesa_kernel *k, GLuint value)
{
    const struct mesa_kernel_node *n = k->nodes + value;
    return n->uniform || (n->op == MESA_K_INPUT &&
        n->index == FRAG_ATTRIB_FOGC && n->component == 1);
}

static void
span8_load(struct kernel_assembler *Dst, const struct mesa_kernel *k,
            GLuint value, GLint target)
{
    GLint reg = Dst->registers[value];
    if (reg >= 0) {
        if (reg != target) {
            | vmovaps ymm(target), ymm(reg)
        }
    } else if (span8_scalar(k, value)) {
        | vbroadcastss ymm(target), dword [rax + value * 16]
    } else {
        | vmovups ymm(target), [rax + k->count * 16 + value * 32]
    }
}
''' + (experiment / 'inputs.dasc').read_text() + '\n' + '\n'.join(lines) + '\n'
marker = 'static GLboolean\nkernel_x64_emit(struct kernel_assembler *Dst, const struct mesa_kernel *k)'
replace('src/shader/prog_kernel_x64.dasc', marker, wide + '\n' + marker)
replace('src/shader/prog_kernel_x64.dasc', '    GLboolean emitted = GL_FALSE;',
        '    const GLuint span8_label = packet_label + (k->derivatives ? 3 * packet_stride : 0);\n'
        '    const GLboolean span8 = span && span8_enabled();\n'
        '    GLboolean emitted = GL_FALSE;')
replace('src/shader/prog_kernel_x64.dasc',
        '    dasm_growpc(Dst, span ? packet_label + (k->derivatives ? 3 * packet_stride : 0) : span_label);',
        '    dasm_growpc(Dst, span8 ? span8_label + 2 + 3 * k->count + 5 * FRAG_ATTRIB_MAX * 4 :\n'
        '                span ? span8_label : span_label);')
replace('src/shader/prog_kernel_x64.dasc', '        return GL_TRUE;\n    }\n    for (i = 0; i < k->stage_count;',
        '''        if (span8) {
            memset(Dst->registers, 0xff, k->count * sizeof(GLint));
            memset(Dst->resident, 0xff, sizeof(Dst->resident));
            memset(Dst->last_use, 0, k->count * sizeof(GLuint));
            for (step = first; step < k->count; ++step) {
                const struct mesa_kernel_node *n = k->nodes + k->schedule[step];
                GLuint arity = n->op <= MESA_K_RSQ ? 1 : n->op == MESA_K_SELECT ? 3 : 2;
                for (c = 0; c < arity; ++c) Dst->last_use[n->src[c]] = step;
            }
            if (!span8_emit_range(Dst, k, first, k->count, span8_label,
                                 span8_label + 2, GL_FALSE, GL_FALSE, GL_TRUE)) return GL_FALSE;
            Dst->span8_label = span8_label;
        }
        return GL_TRUE;
    }
    for (i = 0; i < k->stage_count;''')
replace('src/shader/prog_kernel_jit.c', '    GLuint span_label;',
        '    GLuint span_label;\n    GLuint span8_label;')
replace('src/shader/prog_kernel_jit.c', '#include "prog_kernel_x64.h"',
        (experiment / 'helper.c').read_text() + '\n#include "prog_kernel_x64.h"')
replace('src/shader/prog_kernel_jit.c', '    a->code = kernel_code_alloc(a->size);',
        '''    if (a->span8_label) {
        const int offset = dasm_getpclabel(a, a->span8_label);
        if (offset < 0 || (size_t) offset >= a->size) goto cleanup;
    }
    a->code = kernel_code_alloc(a->size);''')
replace('src/shader/prog_kernel_jit.c', '    a->code = NULL;\ncleanup:',
        '''    if (a->span8_label) {
        void *entry = (GLubyte *) a->code + dasm_getpclabel(a, a->span8_label);
        memcpy(&k->native_span8, &entry, sizeof(k->native_span8));
    }
    a->code = NULL;
cleanup:''')
replace('src/shader/prog_kernel.h', '    GLfloat inverseQ[4];', '    GLfloat inverseQ[8];')
replace('src/shader/prog_kernel.h', '    /* Advance one to three samples,',
        '''    /* Experiment only: full covered packets use an additional private
     * varying bank after the ordinary bank. No narrow scratch is published. */
    void (*native_span8)(GLfloat (*)[4], const struct mesa_kernel_span_packet *,
                        GLfloat (*)[4]);
    /* Advance one to three samples,''')
replace('src/shader/prog_execute.c', 'calloc(fast->kernel->count, sizeof(*fast->kernelValues));',
        'calloc(fast->kernel->count * (fast->kernel->native_span8 ? 3 : 1), sizeof(*fast->kernelValues));')
replace('src/shader/prog_execute.c', 'calloc(kernel->count, sizeof(*program->kernelValues));',
        'calloc(kernel->count * (kernel->native_span8 ? 3 : 1), sizeof(*program->kernelValues));')
replace('src/shader/prog_execute.c',
        'return sizeof(*snapshot) + program->kernel->count * sizeof(*program->kernelValues) +',
        'return sizeof(*snapshot) + program->kernel->count *\n'
        '        (program->kernel->native_span8 ? 3 : 1) * sizeof(*program->kernelValues) +')
marker = '    for (base = 0; base < count; base += 4) {\n        const GLuint lanes = MIN2(4, count - base);\n        GLuint bits = 0;\n        GLfloat w[4];'
replace('src/shader/prog_execute.c', marker,
        marker.replace('        const GLuint lanes', (experiment / 'dispatch.c').read_text() + '        const GLuint lanes'))

# Reuse the production native-span fixture helpers without replacing its
# original test entry. The new fixture validates the private scratch contract.
fixture = (parent / 'examples/native_span_test.c').read_text()
assert fixture.count('int\nmain(int argc, char **argv)') == 1
(candidate / 'examples/span4_fixture.h').write_text(
    fixture.replace('int\nmain(int argc, char **argv)', 'int\nspan4_fixture_main(int argc, char **argv)'))
cmake = (parent / 'examples/CMakeLists.txt').read_text()
start = cmake.index('  add_executable(native_span_test ')
end = cmake.index('  foreach (variant cached', start)
extra = cmake[start:end].replace('native_span_test.c', '"' + str(experiment / 'test.c') + '"')
extra = extra.replace('native_span_test', 'span8_test')
extra += 'target_include_directories(span8_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")\n'
p = candidate / 'examples/CMakeLists.txt'
p.write_text(p.read_text() + '\nif(OSMESA_ENABLE_SHADER_JIT)\n' + extra + 'endif()\n')

consumer = repo / '.build-glsl-final-assessment/fragment_bench.c'
benchmark = consumer.read_text()
old = '    "    gl_Position = vec4(a_pos, 1.0);\\n"'
assert benchmark.count(old) == 1
(root / 'perspective_bench.c').write_text(benchmark.replace(old,
    '    "    gl_Position = vec4(a_pos, 1.0 + .25*a_pos.x + .125*a_pos.y);\\n"'))
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
(root / 'prepared.json').write_text(json.dumps(dict(commit=commit,
    sources={str(p.relative_to(parent)): sha(p) for p in parent.rglob('*') if p.is_file()},
    changes={str(p.relative_to(candidate)): sha(p) for p in candidate.rglob('*') if p.is_file()
             and (not (parent / p.relative_to(candidate)).exists() or sha(p) != sha(parent / p.relative_to(candidate)))},
    experiment={p.name: sha(p) for p in experiment.iterdir() if p.is_file()},
    consumer_source_sha256=sha(consumer)), indent=2) + '\n')
print('Prepared pristine parent, private fused span8 candidate and perspective consumer')
