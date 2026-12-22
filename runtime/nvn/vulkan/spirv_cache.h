// Tidying of the SPIR-V disk cache, cache/spirv (spirv_cache.c). No Vulkan dependency, so the host test
// (tools/test_spirv_cache.c) builds it alone.
#pragma once

// Run once a start, before any shader is compiled (device.c, with shader_translator_tag's tag). If <dir>.tag
// doesn't say tag (another translator or cache format, or no tag yet), every <16 hex>.spv file in dir is removed (and
// the <16 hex>.spv.<hex> temp files an interrupted store left) and the tag is written. Returns the number of files removed, -1 if the
// tag already matched.
int vk_spirv_cache_check(const char *dir, const char *tag);
