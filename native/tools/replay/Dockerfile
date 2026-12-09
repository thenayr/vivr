# The replay image: the payload build image (glslang, spirv-tools) + g++, the Vulkan headers and loader, and Mesa's CPU
# Vulkan driver (lavapipe), so the console's own compute shaders run on the PC. replay.py build makes it:
#   docker build -t vivr-replay native/tools/replay
FROM mvfg-build:latest
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        mesa-vulkan-drivers libvulkan-dev g++ && rm -rf /var/lib/apt/lists/*
ENV VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json
