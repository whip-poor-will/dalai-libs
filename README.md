# From-scratch implementation of the Source particles and dmxloader libraries, in modern C++

This allows you to replace the proprietary blobs for particles and dmxloader that ship with the Source SDK, as to have better potential for optimization (probably runs worse atm), add new features, extend existing functionality, or fix old bugs, and especially fix any potential security issues proactively without having to wait for Valve, particularly for mods based on SDKs that are no longer receiving regular security updates.

Particularly regarding the particles library, expect behavior to be different, this was tested against a ton of real particles but Valve is great at giving operators names that lie about what they do. This is sometimes accounted for where it produced a visual difference? But there are likely still subtle differences. Any content you've already authored may look different, but hopefully in ways that are obvious and predictable in the particle editor.

This is based on Alien Swarm ultimately. A few operators were ported from Team Fortress 2 for compatibility, but don't put as much stock in them. We aren't lawyers and this comes with no warranty etc. etc. but the goal of this project was to do it clean-room so that other projects could safely incorporate it. We had one programmer reading disassembly of the particles.lib file that comes with the SDKs and then writing a spec that gave a broad overview of what the library needs to expose and what each operator does, and then another programmer using that spec to write the implementation. We believe nothing in the spec was copyright-infringing, and the developer who wrote the spec has not touched this code.

Some things were left out because they were nightmares or because they seemed like they weren't worth the engineering effort. Particle snapshots were probably a Dota leftover, render_blobs is a separate and more legally dubious project that we didn't have any use for in our project.

The first draft was garbage and ran 3.5x slower than stock but it has gradually shaped up over time through internal dogfooding, we have been authoring original particles against this code and fixing it around the edges where possible. It's also undergone several refactors as compilers have landed features that helped us clean it up (particularly static reflection).

We think it should handle most existing PCFs. For authoring new content, we recommend using the PET from Alien Swarm. This engine branch already broke compatibility with older particles, and that should be reflected in our implementation, so you're most likely to get accurate results there. Our dmxloader implementation allows you to load the newer PCF format in your SDK2013 mod. If you have a license and can compile your own pet.dll, you can link with our library, or you can use an external particle editor.

## Usage
We recommend using the static libs from the releases tab, copy these into your project to replace the ones bundled with source-sdk-2013 or the ASW SDK. You must use both dmxloader and particles, they rely on each other. Symlink particles_srv.a and dmxloader_srv.a as necessary. You'll probably also want to link with -static-libstdc++ on Linux.

At minimum, you will need modified headers on SDK2013. Many of the new features also rely on changes to client code to function properly. We provide patches in the sdk folder for the shader and header changes, and relevant additions to the particle code, they should apply cleanly onto source-sdk-2013 and the ASW SDK at time of writing (use --ignore-whitespace if your line endings are fucked up). On SDK2013, you'll also need to enable the game_shader_generic_std project so that you override the stock shaders, and compile the SpriteCard and SplineCard VCS.

The prebuilt libs target x86-64-v2, the Steam HW survey puts SSE4.2 adoption at 99.88% (once you subtract the machines that erroneously report no supported features) and Win11 requires it now.

ASW is sort of supported. It doesn't support everything TF2 does since some of the operators that TF2 added in Jungle Inferno require additional data that ASW doesn't provide, and which would change the memory layout and maybe break PET if added, but I haven't looked into it too deeply. If you really want them then I encourage experimentation, but as with TF2, any new operators need to be added externally since PET only knows about what it was compiled with. I'm including a much smaller patch for the few things it needs (optional, mostly only relevant if you're building the lib yourself or if you want to make use of the new exposed functions), including some Clang fixes so no one else has to go through that. SDK2013SP is caveat emptor.

Building from scratch is really annoying right now and I'll change this as soon as it isn't. See more below.

## Building

Our primary development target has been GCC on Linux. A bleeding-edge GCC may be required, use the gcc-snapshot package, or the closest equivalent for your distribution. For Windows, we use clang-p2996, and hope to move to upstream Clang once static reflection support is mature. `pre` statements aren't functional on Clang builds, see particles/clang.h.

## Contributing

Small fixes may be accepted but, in an age of vibeslop, we will be extremely skeptical of large pull requests and may silently ignore or close them if we don't believe the submitter has authored the code themselves. Additionally, we currently consider it out-of-scope to add original operators, or operators from Portal 2 and newer titles. Please fork the project if you think you might rely on these. Welcome changes include optimizations and targeted fixes.

## License

To whatever extent we have any copyright over this code, we release it as MPL 2.0. I'm pretty sure that means you can link it into your mod but if you make any changes, you need to publish your changes to this code alone. We can relicense if this creates any problems, just open an issue. If you're a good person then you should also just open-source the rest of your mod and support the community you grew out of.

The bundled patches are covered by the Source 1 SDK license, which is also included.

## Why are you using all of these bullshit C++ features that no one else knows how to read or write

You aren't autistic enough to be making Source mods.
