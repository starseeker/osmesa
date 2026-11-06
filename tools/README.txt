Regenerating the retained slang common builtins
==============================================

The common builtin source was recovered from Mesa commit
73b8ee412110598b5c54ac695fcfce2878fdbe07. Before the atan correction,
regenerating it produced exactly the byte sequence already checked into
slang_common_builtin_gc.h. The atan(0,-1) correction follows Mesa commit
3d038a3ed2d8325c4b826f13b62398b3ed33f3ba.

From the repository root:

  cc -O2 tools/generate_slang_builtin.c -o /tmp/generate_slang_builtin
  /tmp/generate_slang_builtin \
    src/shader/slang/library/slang_common_builtin.gc \
    src/shader/slang/library/slang_common_builtin_gc.h

The helper uses the retained grammar and shader syntax directly. It has
no library dependencies and is not part of the normal build. The generated
header remains checked in, so building OSMesa does not require generation.
