# cmake -DSRC=<gambit install dir> -DDEST=<resource dir> -DLICENSES=<dir> -P ZincGambitStage.cmake
# Copies the part of Gambit's install lib/ that `import` needs at run time (module sources
# *.scm/*.sld, the precompiled *.o1 objects in the <name>@gambit<ver>@C folders, which Gambit
# 4.9.8 needs: the sources alone do not load, "Unbound variable: srfi/1#map") into <DEST>/lib.
# Also stages Zinc's own gsi (the Gambit interpreter, which language services can run) as
# <DEST>/bin/gsi (gsi.exe with -DEXE_SUFFIX=.exe). A relocated gsi does not know where its library
# is: start it with `-:~~=<DEST>` as the FIRST argument (ZINC_GAMBIT_DIR is that folder).
# Left out: the generated *.c files, the JavaScript backend (@js folders, *.js) and static libraries.
if(NOT SRC OR NOT DEST)
    message(FATAL_ERROR "ZincGambitStage: SRC and DEST are required")
endif()
file(REMOVE_RECURSE "${DEST}")
file(COPY "${SRC}/lib" DESTINATION "${DEST}"
    PATTERN "*@js" EXCLUDE
    PATTERN "*.c" EXCLUDE
    PATTERN "*.js" EXCLUDE
    PATTERN "*.a" EXCLUDE
    PATTERN "*.txt" EXCLUDE)
set(_gsi "${SRC}/bin/gsi${EXE_SUFFIX}")
if(EXISTS "${_gsi}")
    file(COPY "${_gsi}" DESTINATION "${DEST}/bin"
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
else()
    message(FATAL_ERROR "ZincGambitStage: ${_gsi} is missing")
endif()
foreach(_lic LICENSE-APACHE-2.0 LICENSE-LGPL-2.1)
    if(LICENSES AND EXISTS "${LICENSES}/${_lic}")
        file(COPY "${LICENSES}/${_lic}" DESTINATION "${DEST}")
    endif()
endforeach()
