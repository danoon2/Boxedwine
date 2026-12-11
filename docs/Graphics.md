# Graphics and Passthrough

Boxedwine does not emulate a complete physical graphics card for Wine. Wine
and the application issue graphics requests in the guest; Boxedwine translates
the relevant calls and data across the guest/host boundary to an available
graphics implementation. Which path is used depends on the application, Wine
configuration, Boxedwine build and host capabilities.

```text
Windows game
  |-- DirectDraw / Direct3D --> Wine graphics implementation
  |                                |-- OpenGL --> Boxedwine OpenGL bridge
  |                                `-- Vulkan --> Boxedwine Vulkan bridge
  `-- OpenGL / Vulkan ------------> guest graphics libraries and bridge
                                                  |
                                                  v
                                      Host driver or browser WebGL
```

This is a simplified view. Window management and software-rendered Windows
graphics also involve Wine, X11 and Boxedwine's presentation code.

## OpenGL

Wine or an application can use OpenGL through guest-side libraries. Boxedwine
dispatches supported GL operations to the selected host implementation. The
bridge must interpret guest arguments and marshal arrays, pointers, strings and
other data between the guest's 32-bit address space and the host. It also
coordinates contexts, drawables, window changes and presentation.

Native builds can use hardware OpenGL or another configured implementation.
For example, the Windows launcher exposes several OpenGL implementation
choices; the Linux launcher uses the host driver. These choices are separate
from Wine's renderer and GLX/EGL settings. Availability and behavior depend on
the platform and driver.

Start with [source/opengl](../source/opengl), including
[glcommon.cpp](../source/opengl/glcommon.cpp),
[glMarshal.cpp](../source/opengl/glMarshal.cpp) and
[SDL context handling](../source/opengl/sdl/sdlgl.cpp).

## DirectDraw and Direct3D

Wine implements Windows graphics APIs and, in the WineD3D OpenGL path,
translates DirectDraw/Direct3D operations to OpenGL. A different configuration
can use DXVK to translate supported Direct3D calls to Vulkan. The chosen Wine
filesystem, Wine settings, graphics backend and host driver all affect the
result. Supporting a graphics API does not guarantee every game or feature
works.

Wine's GDI renderer is an alternative for some older 2D DirectDraw games. It is
not a general-purpose 3D acceleration setting: selecting it can turn off
Direct3D rendering for an application. The launcher exposes Wine renderer
settings separately from host OpenGL implementation choices.

## Vulkan

When Vulkan support is enabled, Boxedwine bridges supported guest Vulkan calls
to the host Vulkan implementation. Guest pointers and structures need
translation, and guest-visible handles must be associated with their host
counterparts. The bridge also tracks resources, memory and presentation
objects; it is more than a direct forwarding of a guest pointer to the driver.

See [source/vulkan](../source/vulkan), particularly
[vulkancommon.cpp](../source/vulkan/vulkancommon.cpp),
[vk_host.cpp](../source/vulkan/vk_host.cpp) and
[vk_host_marshal.cpp](../source/vulkan/vk_host_marshal.cpp). Vulkan and DXVK
compatibility depends on the build, driver and extensions available on the
host.

## Browser graphics

Browser builds use WebGL rather than unrestricted desktop OpenGL. Boxedwine
and its patched Wine graphics components adapt supported calls and shaders to
the browser environment. The Direct3D-to-WebGL path targets Direct3D 9 and
earlier; Direct3D 10 and later are not supported by that browser path. A game
that works with native OpenGL or Vulkan can still encounter WebGL feature,
memory or performance limits.

Browser window, canvas, input and threading behavior also affect presentation.
See the [Emscripten build instructions](../project/emscripten/buildInstructions.md)
for build modes and requirements, and the [Wine filesystem builder](../tools/buildWine/README.md)
for the separately packaged Wine and WebGL components.

## Diagnosing a graphics problem

First record the host, engine and filesystem versions, the selected Wine
renderer, and whether the problem occurs in a native or browser build. A Wine
API translation problem, a guest/host marshalling error, a windowing problem
and a host driver limitation can produce similar symptoms. Compare the same
application and settings across paths where possible, and change one setting
at a time. For user-facing suggestions, see
[Troubleshooting games and apps](Troubleshooting-Games-Apps.md).
