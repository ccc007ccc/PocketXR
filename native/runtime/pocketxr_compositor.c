// Copyright 2019-2024, Collabora, Ltd.
// Copyright 2025-2026, NVIDIA CORPORATION.
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief  Null compositor implementation.
 *
 * Originally based on src/xrt/compositor/main/comp_compositor.c
 *
 * @author Jakob Bornecrantz <jakob@collabora.com>
 * @author Lubosz Sarnecki <lubosz.sarnecki@collabora.com>
 * @author Rylie Pavlik <rylie.pavlik@collabora.com>
 * @ingroup comp_null
 */

#include "pocketxr_compositor.h"
#include "profile.h"
#include "runtime_bridge.h"

#include "os/os_time.h"

#include "util/u_misc.h"
#include "util/u_pacing.h"
#include "util/u_time.h"
#include "util/u_debug.h"
#include "util/u_verify.h"
#include "util/u_handles.h"
#include "util/u_trace_marker.h"

#include "util/comp_vulkan.h"

#include "multi/comp_multi_interface.h"
#include "xrt/xrt_compositor.h"
#include "xrt/xrt_device.h"


#include <stdint.h>
#include <stdio.h>

void pocketxr_set_pacer_period(struct u_pacing_compositor *upc, int64_t period_ns);

DEBUG_GET_ONCE_LOG_OPTION(log, "XRT_COMPOSITOR_LOG", U_LOGGING_INFO)
DEBUG_GET_ONCE_NUM_OPTION(fps, "XRT_COMPOSITOR_PXR_FPS", 72)


/*
 *
 * Helper functions.
 *
 */

static struct vk_bundle *
get_vk(struct pocketxr_compositor *c)
{
	return &c->base.vk;
}


/*
 *
 * Vulkan extensions.
 *
 */

static const char *instance_extensions_common[] = {
    VK_KHR_EXTERNAL_FENCE_CAPABILITIES_EXTENSION_NAME,      //
    VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME,     //
    VK_KHR_EXTERNAL_SEMAPHORE_CAPABILITIES_EXTENSION_NAME,  //
    VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME, //
};

static const char *required_device_extensions[] = {
    VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,      //
    VK_KHR_EXTERNAL_FENCE_EXTENSION_NAME,            //
    VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,           //
    VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME,        //
    VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME, //

// Platform version of "external_memory"
#if defined(XRT_GRAPHICS_BUFFER_HANDLE_IS_FD)
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,

#elif defined(XRT_GRAPHICS_BUFFER_HANDLE_IS_AHARDWAREBUFFER)
    VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
    VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME,
    VK_KHR_MAINTENANCE_1_EXTENSION_NAME,
    VK_KHR_BIND_MEMORY_2_EXTENSION_NAME,
    VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,

#elif defined(XRT_GRAPHICS_BUFFER_HANDLE_IS_WIN32_HANDLE)
    VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,

#else
#error "Need port!"
#endif

// Platform version of "external_fence" and "external_semaphore"
#if defined(XRT_GRAPHICS_SYNC_HANDLE_IS_FD) // Optional

#elif defined(XRT_GRAPHICS_SYNC_HANDLE_IS_WIN32_HANDLE)
    VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME, //
    VK_KHR_EXTERNAL_FENCE_WIN32_EXTENSION_NAME,     //

#else
#error "Need port!"
#endif
};

static const char *optional_device_extensions[] = {
    VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME, //
    VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME,   //

// Platform version of "external_fence" and "external_semaphore"
#if defined(XRT_GRAPHICS_SYNC_HANDLE_IS_FD)      // Optional
    VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME, //
    VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME,     //

#elif defined(XRT_GRAPHICS_SYNC_HANDLE_IS_WIN32_HANDLE) // Not optional

#else
#error "Need port!"
#endif

#ifdef VK_KHR_global_priority
    VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME,
#endif
#ifdef VK_KHR_image_format_list
    VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME,
#endif
#ifdef VK_KHR_maintenance1
    VK_KHR_MAINTENANCE_1_EXTENSION_NAME,
#endif
#ifdef VK_KHR_maintenance2
    VK_KHR_MAINTENANCE_2_EXTENSION_NAME,
#endif
#ifdef VK_KHR_timeline_semaphore
    VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME,
#endif
#ifdef VK_EXT_calibrated_timestamps
    VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME,
#endif
#ifdef VK_KHR_calibrated_timestamps
    VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME,
#endif
#ifdef VK_EXT_robustness2
    VK_EXT_ROBUSTNESS_2_EXTENSION_NAME,
#endif
};

static VkResult
select_instances_extensions(struct pocketxr_compositor *c,
                            struct u_extension_list_builder *required_builder,
                            struct u_extension_list_builder *optional_builder)
{
#ifdef VK_KHR_get_surface_capabilities2
	u_extension_list_builder_append(optional_builder, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
#endif
#ifdef VK_EXT_display_surface_counter
	u_extension_list_builder_append(optional_builder, VK_EXT_DISPLAY_SURFACE_COUNTER_EXTENSION_NAME);
#endif

	return VK_SUCCESS;
}

static bool
compositor_init_vulkan(struct pocketxr_compositor *c)
{
	struct vk_bundle *vk = get_vk(c);
	VkResult ret;

	// every backend needs at least the common extensions
	struct u_extension_list_builder *required_instance_ext_builder = u_extension_list_builder_create_from_array( //
	    instance_extensions_common,                                                                              //
	    ARRAY_SIZE(instance_extensions_common));                                                                 //

	struct u_extension_list_builder *optional_instance_ext_builder = u_extension_list_builder_create();

	ret = select_instances_extensions(c, required_instance_ext_builder, optional_instance_ext_builder);
	if (ret != VK_SUCCESS) {
		VK_ERROR(vk, "select_instances_extensions: %s\n\tFailed to select instance extensions.",
		         vk_result_string(ret));
		u_extension_list_builder_destroy(&required_instance_ext_builder);
		u_extension_list_builder_destroy(&optional_instance_ext_builder);
		return ret;
	}

	// Consumes the builder and returns a new list.
	struct u_extension_list *required_instance_ext_list =
	    u_extension_list_builder_build(&required_instance_ext_builder);
	struct u_extension_list *optional_instance_ext_list =
	    u_extension_list_builder_build(&optional_instance_ext_builder);

	struct u_extension_list *required_device_extension_list =
	    u_extension_list_create_from_array(required_device_extensions, ARRAY_SIZE(required_device_extensions));

	struct u_extension_list *optional_device_extension_list =
	    u_extension_list_create_from_array(optional_device_extensions, ARRAY_SIZE(optional_device_extensions));

	struct comp_vulkan_arguments vk_args = {
	    .get_instance_proc_address = vkGetInstanceProcAddr,
	    .required_instance_version = VK_MAKE_VERSION(1, 0, 0),
	    .required_instance_extensions = required_instance_ext_list,
	    .optional_instance_extensions = optional_instance_ext_list,
	    .required_device_extensions = required_device_extension_list,
	    .optional_device_extensions = optional_device_extension_list,
	    .log_level = c->settings.log_level,
	    .only_compute_queue = false, // Regular GFX
	    .selected_gpu_index = -1,    // Auto
	    .client_gpu_index = -1,      // Auto
	    .timeline_semaphore = true,  // Flag is optional, not a hard requirement.
	};

	struct comp_vulkan_results vk_res = {0};
	bool bundle_ret = comp_vulkan_init_bundle(vk, &vk_args, &vk_res);

	u_extension_list_destroy(&required_instance_ext_list);
	u_extension_list_destroy(&optional_instance_ext_list);
	u_extension_list_destroy(&required_device_extension_list);
	u_extension_list_destroy(&optional_device_extension_list);

	if (!bundle_ret) {
		return false;
	}

	// clang-format off
	static_assert(ARRAY_SIZE(vk_res.client_gpu_deviceUUID.data) == XRT_UUID_SIZE, "array size mismatch");
	static_assert(ARRAY_SIZE(vk_res.selected_gpu_deviceUUID.data) == XRT_UUID_SIZE, "array size mismatch");
	static_assert(ARRAY_SIZE(vk_res.client_gpu_deviceUUID.data) == ARRAY_SIZE(c->sys_info.client_vk_deviceUUID.data), "array size mismatch");
	static_assert(ARRAY_SIZE(vk_res.selected_gpu_deviceUUID.data) == ARRAY_SIZE(c->sys_info.compositor_vk_deviceUUID.data), "array size mismatch");
	static_assert(ARRAY_SIZE(vk_res.client_gpu_deviceLUID.data) == XRT_LUID_SIZE, "array size mismatch");
	static_assert(ARRAY_SIZE(vk_res.client_gpu_deviceLUID.data) == ARRAY_SIZE(c->sys_info.client_d3d_deviceLUID.data), "array size mismatch");
	// clang-format on

	c->sys_info.client_vk_deviceUUID = vk_res.client_gpu_deviceUUID;
	c->sys_info.compositor_vk_deviceUUID = vk_res.selected_gpu_deviceUUID;
	c->sys_info.client_d3d_deviceLUID = vk_res.client_gpu_deviceLUID;
	c->sys_info.client_d3d_deviceLUID_valid = vk_res.client_gpu_deviceLUID_valid;

	// Tie the lifetimes of swapchains to Vulkan.
	xrt_result_t xret = comp_swapchain_shared_init(&c->base.cscs, vk);
	if (xret != XRT_SUCCESS) {
		return false;
	}

	return true;
}


/*
 *
 * Other init functions.
 *
 */

static bool
compositor_init_pacing(struct pocketxr_compositor *c)
{
	xrt_result_t xret = u_pc_fake_create(c->settings.frame_interval_ns, os_monotonic_get_ns(), &c->upc);
	if (xret != XRT_SUCCESS) {
		PXR_ERROR(c, "Failed to create fake pacing helper!");
		return false;
	}

	return true;
}

static bool
compositor_init_info(struct pocketxr_compositor *c)
{
	struct xrt_compositor_info *info = &c->base.base.base.info;

	struct comp_vulkan_formats formats = {0};
	comp_vulkan_formats_check(get_vk(c), &formats);
	comp_vulkan_formats_copy_to_info(&formats, info);
	comp_vulkan_formats_log(c->settings.log_level, &formats);

	return true;
}

static bool
compositor_init_sys_info(struct pocketxr_compositor *c, struct xrt_device *xdev)
{
	struct xrt_system_compositor_info *sys_info = &c->sys_info;

	/*
	 * Required by OpenXR spec (minimum 16).
	 *
	 * NOTE: When using Vulkan compositor components (c/render, c/util),
	 * call render_max_layers_capable() to clamp this value based on
	 * actual device limits.
	 */
	sys_info->max_layers = XRT_MAX_LAYERS;

	uint32_t view_count = xdev->hmd->view_count;
	enum xrt_view_type view_type = 0; // Invalid

	switch (view_count) {
	case 0: U_LOG_E("Bug detected: HMD \"%s\" xdev->hmd.view_count must be > 0!", xdev->str); return false;
	case 1: view_type = XRT_VIEW_TYPE_MONO; break;
	case 2: view_type = XRT_VIEW_TYPE_STEREO; break;
	default:
		U_LOG_E("Bug detected: HMD \"%s\" xdev->hmd.view_count must be 1 or 2, not %u!", xdev->str, view_count);
		return false;
	}

	// UUIDs and LUID already set in vk init.
	(void)sys_info->compositor_vk_deviceUUID;
	(void)sys_info->client_vk_deviceUUID;
	(void)sys_info->client_d3d_deviceLUID;
	(void)sys_info->client_d3d_deviceLUID_valid;
	// clang-format off
	for (uint32_t i = 0; i < view_count; ++i) {
		uint32_t w = xdev->hmd->views[i].display.w_pixels;
		uint32_t h = xdev->hmd->views[i].display.h_pixels;
		if (w == 0 || h == 0) {
			U_LOG_E("Bug detected: HMD \"%s\" xdev->hmd.views[%u].display size must be > 0!", xdev->str, i);
			return false;
		}

		c->view_configs[0].views[i].recommended.width_pixels  = w;
		c->view_configs[0].views[i].recommended.height_pixels = h;
		c->view_configs[0].views[i].recommended.sample_count  = 1;
		c->view_configs[0].views[i].max.width_pixels          = w;
		c->view_configs[0].views[i].max.height_pixels         = h;
		c->view_configs[0].views[i].max.sample_count          = 1;
	}
	// clang-format on
	c->view_configs[0].view_type = view_type;
	c->view_configs[0].view_count = view_count;
	sys_info->view_types[0] = c->view_configs[0].view_type;
	sys_info->view_type_count = 1; // Only one view config type supported.

	// Copy the list directly.
	assert(xdev->hmd->blend_mode_count <= XRT_MAX_DEVICE_BLEND_MODES);
	assert(xdev->hmd->blend_mode_count != 0);
	assert(xdev->hmd->blend_mode_count <= ARRAY_SIZE(sys_info->supported_blend_modes));
	for (size_t i = 0; i < xdev->hmd->blend_mode_count; ++i) {
		assert(u_verify_blend_mode_valid(xdev->hmd->blend_modes[i]));
		sys_info->supported_blend_modes[i] = xdev->hmd->blend_modes[i];
	}
	sys_info->supported_blend_mode_count = (uint8_t)xdev->hmd->blend_mode_count;

	// Refresh rates.
	sys_info->refresh_rate_count = 1;
	sys_info->refresh_rates_hz[0] = (float)(1. / time_ns_to_s(c->settings.frame_interval_ns));

	return true;
}


/*
 *
 * Member functions.
 *
 */

static xrt_result_t
pocketxr_compositor_begin_session(struct xrt_compositor *xc, const struct xrt_begin_session_info *type)
{
	struct pocketxr_compositor *c = pocketxr_compositor(xc);
	PXR_DEBUG(c, "BEGIN_SESSION");

	/*
	 * No logic needed here for the null compositor, if using the null
	 * compositor as a base for a new compositor put desired logic here.
	 */

	return XRT_SUCCESS;
}

static xrt_result_t
pocketxr_compositor_end_session(struct xrt_compositor *xc)
{
	struct pocketxr_compositor *c = pocketxr_compositor(xc);
	PXR_DEBUG(c, "END_SESSION");

	/*
	 * No logic needed here for the null compositor, if using the null
	 * compositor as a base for a new compositor put desired logic here.
	 */

	return XRT_SUCCESS;
}

static xrt_result_t
pocketxr_compositor_predict_frame(struct xrt_compositor *xc,
                              int64_t *out_frame_id,
                              int64_t *out_wake_time_ns,
                              int64_t *out_predicted_gpu_time_ns,
                              int64_t *out_predicted_display_time_ns,
                              int64_t *out_predicted_display_period_ns)
{
	COMP_TRACE_MARKER();

	struct pocketxr_compositor *c = pocketxr_compositor(xc);
	PXR_TRACE(c, "PREDICT_FRAME");

	int64_t now_ns = os_monotonic_get_ns();
	int64_t null_desired_present_time_ns = 0;
	int64_t null_present_slop_ns = 0;
	int64_t null_min_display_period_ns = 0;

	pocketxr_set_pacer_period(c->upc, U_TIME_1S_IN_NS / pocketxr_refresh_hz());
	u_pc_predict(                        //
	    c->upc,                          // upc
	    now_ns,                          // now_ns
	    out_frame_id,                    // out_frame_id
	    out_wake_time_ns,                // out_wake_up_time_ns
	    &null_desired_present_time_ns,   // out_desired_present_time_ns
	    &null_present_slop_ns,           // out_present_slop_ns
	    out_predicted_display_time_ns,   // out_predicted_display_time_ns
	    out_predicted_display_period_ns, // out_predicted_display_period_ns
	    &null_min_display_period_ns);    // out_min_display_period_ns

	return XRT_SUCCESS;
}

static xrt_result_t
pocketxr_compositor_mark_frame(struct xrt_compositor *xc,
                           int64_t frame_id,
                           enum xrt_compositor_frame_point point,
                           int64_t when_ns)
{
	COMP_TRACE_MARKER();

	struct pocketxr_compositor *c = pocketxr_compositor(xc);
	PXR_TRACE(c, "MARK_FRAME %i", point);

	switch (point) {
	case XRT_COMPOSITOR_FRAME_POINT_WOKE:
		pocketxr_latch_woke(frame_id, when_ns);
		u_pc_mark_point(c->upc, U_TIMING_POINT_WAKE_UP, frame_id, when_ns);
		return XRT_SUCCESS;
	default: assert(false);
	}

	return XRT_SUCCESS;
}

static xrt_result_t
pocketxr_compositor_begin_frame(struct xrt_compositor *xc, int64_t frame_id)
{
	struct pocketxr_compositor *c = pocketxr_compositor(xc);
	PXR_TRACE(c, "BEGIN_FRAME");

	// Between timing broadcast and layer transfer, outside Monado's client lock.
	pocketxr_latch_begin(frame_id);

	return XRT_SUCCESS;
}

static xrt_result_t
pocketxr_compositor_discard_frame(struct xrt_compositor *xc, int64_t frame_id)
{
	struct pocketxr_compositor *c = pocketxr_compositor(xc);
	PXR_TRACE(c, "DISCARD_FRAME");

	// A skipped application frame is a normal lifecycle event.

	return XRT_SUCCESS;
}

static xrt_result_t
pocketxr_compositor_layer_commit(struct xrt_compositor *xc, xrt_graphics_sync_handle_t sync_handle)
{
    struct pocketxr_compositor *c = pocketxr_compositor(xc);
    // The multi-compositor waits on the app's fence before invoking us.
    u_graphics_sync_unref(&sync_handle);
    int64_t frame_id = c->base.layer_accum.data.frame_id;
    u_pc_mark_point(c->upc, U_TIMING_POINT_BEGIN, frame_id, os_monotonic_get_ns());
    xrt_result_t result = pocketxr_render_layers(&c->base.layer_accum);
    u_pc_mark_point(c->upc, U_TIMING_POINT_SUBMIT_BEGIN, frame_id, os_monotonic_get_ns());
    u_pc_mark_point(c->upc, U_TIMING_POINT_SUBMIT_END, frame_id, os_monotonic_get_ns());
    comp_swapchain_shared_garbage_collect(&c->base.cscs);
    return result;
}

static void
pocketxr_compositor_destroy(struct xrt_compositor *xc)
{
	struct pocketxr_compositor *c = pocketxr_compositor(xc);
	struct vk_bundle *vk = get_vk(c);

	PXR_DEBUG(c, "POCKETXR_COMP_DESTROY");
	pocketxr_render_shutdown();

	// Make sure we don't have anything to destroy.
	comp_swapchain_shared_garbage_collect(&c->base.cscs);

	// Must be destroyed before Vulkan.
	comp_swapchain_shared_destroy(&c->base.cscs, vk);

	if (vk->device != VK_NULL_HANDLE) {
		vk->vkDestroyDevice(vk->device, NULL);
		vk->device = VK_NULL_HANDLE;
	}

	vk_deinit_mutex(vk);

	if (vk->instance != VK_NULL_HANDLE) {
		vk->vkDestroyInstance(vk->instance, NULL);
		vk->instance = VK_NULL_HANDLE;
	}

	comp_base_fini(&c->base);

	u_pc_destroy(&c->upc);

	free(c);
}

static xrt_result_t
pocketxr_compositor_get_display_refresh_rate(struct xrt_compositor *xc, float *out_display_refresh_rate_hz)
{
	*out_display_refresh_rate_hz = (float)pocketxr_refresh_hz();
	return XRT_SUCCESS;
}

static xrt_result_t
pocketxr_compositor_request_display_refresh_rate(struct xrt_compositor *xc, float display_refresh_rate_hz)
{
	return XRT_SUCCESS;
}

static xrt_result_t
pocketxr_compositor_get_view_config(struct xrt_compositor_native *xcn,
                                enum xrt_view_type view_type,
                                struct xrt_view_config *out_view_config)
{
	struct pocketxr_compositor *c = container_of(xcn, struct pocketxr_compositor, base.base);

	for (uint32_t i = 0; i < c->sys_info.view_type_count; i++) {
		if (c->view_configs[i].view_type == view_type) {
			*out_view_config = c->view_configs[i];
			return XRT_SUCCESS;
		}
	}

	return XRT_ERROR_UNSUPPORTED_VIEW_TYPE;
}

/*
 *
 * 'Exported' functions.
 *
 */

xrt_result_t
pocketxr_compositor_create_system(struct xrt_device *xdev, struct xrt_system_compositor **out_xsysc)
{
	struct pocketxr_compositor *c = U_TYPED_CALLOC(struct pocketxr_compositor);

	struct xrt_compositor *iface = &c->base.base.base;
	iface->begin_session = pocketxr_compositor_begin_session;
	iface->end_session = pocketxr_compositor_end_session;
	iface->predict_frame = pocketxr_compositor_predict_frame;
	iface->mark_frame = pocketxr_compositor_mark_frame;
	iface->begin_frame = pocketxr_compositor_begin_frame;
	iface->discard_frame = pocketxr_compositor_discard_frame;
	iface->layer_commit = pocketxr_compositor_layer_commit;
	iface->destroy = pocketxr_compositor_destroy;
	c->base.base.base.get_display_refresh_rate = pocketxr_compositor_get_display_refresh_rate;
	c->base.base.base.request_display_refresh_rate = pocketxr_compositor_request_display_refresh_rate;
	c->settings.log_level = debug_get_log_option_log();
	c->frame.waited.id = -1;
	c->frame.rendering.id = -1;
	long fps = pocketxr_current_profile().refresh_hz;
	if (fps <= 0) {
		PXR_WARN(c, "Invalid XRT_COMPOSITOR_PXR_FPS '%ld', fallback to default", fps);
		fps = 72;
	}
	c->settings.frame_interval_ns = U_TIME_1S_IN_NS / fps;
	c->xdev = xdev;

	PXR_DEBUG(c, "Doing init %p", (void *)c);


	// Do this as early as possible
	comp_base_init(&c->base);


	/*
	 * Main init sequence.
	 */

	if (!compositor_init_pacing(c) ||         //
	    !compositor_init_vulkan(c) ||         //
	    !compositor_init_sys_info(c, xdev) || //
	    !compositor_init_info(c)) {           //
		PXR_DEBUG(c, "Failed to init compositor %p", (void *)c);
		c->base.base.base.destroy(&c->base.base.base);

		return XRT_ERROR_VULKAN;
	}


	PXR_DEBUG(c, "Done %p", (void *)c);

	// Keep Monado predictions and allow a bounded earlier application wake.
	struct u_pacing_app_factory *upaf = NULL;
	xrt_result_t xret = pocketxr_pacing_create(&upaf);
	if (xret != XRT_SUCCESS) {
		pocketxr_compositor_destroy(iface);
		return xret;
	}

	return comp_multi_create_system_compositor(&c->base.base, upaf, pocketxr_compositor_get_view_config, &c->sys_info,
	                                           false, out_xsysc);
}
