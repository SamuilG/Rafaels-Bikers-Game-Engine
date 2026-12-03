This directory is required by the project descriptor's asset-root validation.
Steer loads compiled shaders from the engine installation's `Assets/Shaders/spirv`
directory, bound by `Applications/ApplicationPaths.hpp` before opening a project.
Build the repository's Shaders target together with Editor. Project-local copies
of shader sources or generated SPIR-V are not needed.
