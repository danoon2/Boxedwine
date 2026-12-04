# Fixed-function material regression

`d3d9_material_probe.c` checks emissive color and three specular powers through
the D3D9 fixed-function pipeline. A directional light, constant viewer and
identical vertex normals give a constant half-vector dot product of `sqrt(.8)`.
The expected specular intensity is calculated independently on the CPU. Each
RGB channel allows two levels of rounding error in an 8-bit render target.

Build with MinGW:

```sh
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror \
  tools/testing/wine/tests/d3d9_material_probe.c \
  -o D3D9MaterialProbe.exe -ld3d9 -lm
```

Run on Windows for a D3D9 reference, or copy the executable to an isolated Wine
root's `/files` directory and use Boxedwine with:

```text
-root <root> -zip <filesystem.zip> -w /files -resolution 320x240 -nosound
-hideWindow -env WINE_D3D_CONFIG=renderer=gl,shader_backend=glsl
/bin/wine D3D9MaterialProbe.exe
```

Require four ordered `MATERIAL case=` records, each with `passed=1`, followed
by `MATERIAL RESULT cases=4 failures=0`. Normalize terminal escape sequences
before parsing redirected Wine output. The command-line Boxedwine runtime can
return 1 after a normal Wine shutdown; that exit code alone is not a test result.

Intel Iris Xe with Windows OpenGL driver `31.0.101.4502` loses the active
`ffp_material.emissive` and `ffp_material.shininess` uniforms in Wine's generated
GLSL shader. The same shader reproduces the missing locations in a standalone
native OpenGL program, without Boxedwine or Wine. Merely renaming the uniform
or its fields does not help. Declaring a named material structure restores both
locations while preserving the uniform names and lighting calculations.

With the published filesystem 53, this Intel worker renders black instead of
the emissive color and white for all three specular powers. Native Windows D3D9
passes all four cases; Wine with the named-structure patch also passes all four.
The same patch restores the car and sunglasses reflections in 3DMark2001 SE's
image-quality scenes. NVIDIA's four generated scene images remain byte-identical
in the installed-prefix comparison. This evidence covers that Intel driver;
it does not establish that every Intel OpenGL driver has the defect.

Retained diagnostics and private build identities are under
`tmp/catalog-automation/qualification74/material95*`, with the standalone shader
comparisons under `gl-material93-native`, `gl-material94-native` and
`gl-material95-native`. Both packaged filesystem 54 candidates pass all four
cases on Intel with the normal runtime and no loose Wine overrides. Fresh
3DMark2001 SE installation and playback also pass on NVIDIA through the normal
Win32 and x64 runtimes, with all 18 recorded checkpoints. Candidate artifacts
and source/build records are in `tmp/filesystem-v54-material95`; broad Jenkins
qualification follows publication and the consumer pin update.
