# Embed a text file as a C++ raw string literal.
file(READ "${INPUT}" content)
get_filename_component(outdir "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${outdir}")
file(WRITE "${OUTPUT}" "// Generated from web/index.html. Do not edit.\n#pragma once\nstatic const char kWebIndex[] = R\"DCWHTML(${content})DCWHTML\";\n")
