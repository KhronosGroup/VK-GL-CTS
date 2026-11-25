include_directories(
	..
)

set(DEQP_VK_UTIL_SRCS
	vktDrawUtil.cpp
	vktDrawUtil.hpp
	vktExternalMemoryAndroidHardwareBufferUtil.cpp
	vktExternalMemoryAndroidHardwareBufferUtil.hpp
	vktExternalMemoryUtil.cpp
	vktExternalMemoryUtil.hpp
	vktConstexprVectorUtil.hpp
	vktShaderObjectUtil.cpp
	vktShaderObjectUtil.hpp
	vktIndependentSetsUtil.cpp
	vktIndependentSetsUtil.hpp
	vktComputeRayTracingMixUtil.cpp
	vktComputeRayTracingMixUtil.hpp
	vktLargeBufferTransferUtil.cpp
	vktLargeBufferTransferUtil.hpp
)

add_library(deqp-vk-util STATIC ${DEQP_VK_UTIL_SRCS})
target_link_libraries(deqp-vk-util PUBLIC referencerenderer tcutil vkutil)

add_library(deqp-vksc-util STATIC ${DEQP_VK_UTIL_SRCS})
target_link_libraries(deqp-vksc-util PUBLIC referencerenderer tcutil vkscutil)
