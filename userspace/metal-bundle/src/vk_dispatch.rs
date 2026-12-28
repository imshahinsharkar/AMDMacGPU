// Copyright (c) 2026 Shahin Sharkar
// SPDX-License-Identifier: MIT

//! Zero-dependency dynamic Vulkan 1.3 compute dispatcher and SPIR-V OpEntryPoint parser.
//! Loads `libvulkan.1.dylib` / `libvulkan_radeon.dylib` via `dlopen`/`dlsym` when
//! `AMDMACGPU_VK_DISPATCH=1` is enabled and a pipeline carries compiled SPIR-V.

use std::ffi::{c_char, c_int, c_void, CString};

pub const SPIRV_MAGIC: u32 = 0x0723_0203;
const SPIRV_OP_ENTRY_POINT: u32 = 15;
const SPIRV_EXEC_MODEL_GLCOMPUTE: u32 = 5;

/// Extracts the first `GLCompute` `OpEntryPoint` UTF-8 name from a Vulkan SPIR-V module.
pub fn extract_spirv_compute_entry_point(words: &[u32]) -> Option<String> {
    if words.len() < 5 || words[0] != SPIRV_MAGIC {
        return None;
    }
    let mut i = 5usize;
    while i < words.len() {
        let header = words[i];
        let word_count = (header >> 16) as usize;
        let opcode = header & 0xFFFF;
        if word_count == 0 || i + word_count > words.len() {
            break;
        }
        if opcode == SPIRV_OP_ENTRY_POINT && word_count >= 4 {
            let exec_model = words[i + 1];
            if exec_model == SPIRV_EXEC_MODEL_GLCOMPUTE {
                let mut bytes = Vec::new();
                for &w in &words[(i + 3)..(i + word_count)] {
                    for b in w.to_le_bytes() {
                        if b == 0 {
                            return String::from_utf8(bytes).ok();
                        }
                        bytes.push(b);
                    }
                }
                if !bytes.is_empty() {
                    return String::from_utf8(bytes).ok();
                }
            }
        }
        i += word_count;
    }
    None
}

pub struct VkDispatchBuffer<'a> {
    pub binding: u32,
    pub offset: u64,
    pub data: &'a mut [u8],
}

pub struct VkComputeDispatchJob<'a> {
    pub spirv: &'a [u32],
    pub entry_point: &'a str,
    pub group_count: [u32; 3],
    pub buffers: Vec<VkDispatchBuffer<'a>>,
}

#[cfg(unix)]
mod vulkan_abi {
    use super::*;

    const RTLD_NOW: c_int = 0x2;
    const RTLD_LOCAL: c_int = 0x4;

    extern "C" {
        fn dlopen(filename: *const c_char, flags: c_int) -> *mut c_void;
        fn dlsym(handle: *mut c_void, symbol: *const c_char) -> *mut c_void;
        fn dlclose(handle: *mut c_void) -> c_int;
    }

    type VkResult = i32;
    type VkFlags = u32;
    type VkDeviceSize = u64;
    type VkInstance = *mut c_void;
    type VkPhysicalDevice = *mut c_void;
    type VkDevice = *mut c_void;
    type VkQueue = *mut c_void;
    type VkCommandBuffer = *mut c_void;
    type VkShaderModule = u64;
    type VkDescriptorSetLayout = u64;
    type VkPipelineLayout = u64;
    type VkPipeline = u64;
    type VkPipelineCache = u64;
    type VkBuffer = u64;
    type VkDeviceMemory = u64;
    type VkDescriptorPool = u64;
    type VkDescriptorSet = u64;
    type VkCommandPool = u64;
    type VkFence = u64;

    const VK_SUCCESS: VkResult = 0;
    const VK_API_VERSION_1_3: u32 = (1 << 22) | (3 << 12);

    const VK_STRUCTURE_TYPE_APPLICATION_INFO: i32 = 0;
    const VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO: i32 = 1;
    const VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO: i32 = 2;
    const VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO: i32 = 3;
    const VK_STRUCTURE_TYPE_SUBMIT_INFO: i32 = 4;
    const VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO: i32 = 5;
    const VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO: i32 = 12;
    const VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO: i32 = 16;
    const VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO: i32 = 18;
    const VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO: i32 = 29;
    const VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO: i32 = 30;
    const VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO: i32 = 32;
    const VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO: i32 = 33;
    const VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO: i32 = 34;
    const VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET: i32 = 35;
    const VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO: i32 = 39;
    const VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO: i32 = 40;
    const VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO: i32 = 42;

    const VK_QUEUE_COMPUTE_BIT: VkFlags = 0x0000_0002;
    const VK_SHADER_STAGE_COMPUTE_BIT: VkFlags = 0x0000_0020;
    const VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: i32 = 7;
    const VK_BUFFER_USAGE_STORAGE_BUFFER_BIT: VkFlags = 0x0000_0020;
    const VK_SHARING_MODE_EXCLUSIVE: i32 = 0;
    const VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT: VkFlags = 0x0000_0002;
    const VK_MEMORY_PROPERTY_HOST_COHERENT_BIT: VkFlags = 0x0000_0004;
    const VK_COMMAND_BUFFER_LEVEL_PRIMARY: i32 = 0;
    const VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT: VkFlags = 0x0000_0001;
    const VK_PIPELINE_BIND_POINT_COMPUTE: i32 = 1;
    const VK_WHOLE_SIZE: VkDeviceSize = u64::MAX;

    #[repr(C)]
    struct VkApplicationInfo {
        s_type: i32,
        p_next: *const c_void,
        p_application_name: *const c_char,
        application_version: u32,
        p_engine_name: *const c_char,
        engine_version: u32,
        api_version: u32,
    }

    #[repr(C)]
    struct VkInstanceCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        p_application_info: *const VkApplicationInfo,
        enabled_layer_count: u32,
        pp_enabled_layer_names: *const *const c_char,
        enabled_extension_count: u32,
        pp_enabled_extension_names: *const *const c_char,
    }

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    struct VkExtent3D {
        width: u32,
        height: u32,
        depth: u32,
    }

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    struct VkQueueFamilyProperties {
        queue_flags: VkFlags,
        queue_count: u32,
        timestamp_valid_bits: u32,
        min_image_transfer_granularity: VkExtent3D,
    }

    #[repr(C)]
    struct VkDeviceQueueCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        queue_family_index: u32,
        queue_count: u32,
        p_queue_priorities: *const f32,
    }

    #[repr(C)]
    struct VkDeviceCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        queue_create_info_count: u32,
        p_queue_create_infos: *const VkDeviceQueueCreateInfo,
        enabled_layer_count: u32,
        pp_enabled_layer_names: *const *const c_char,
        enabled_extension_count: u32,
        pp_enabled_extension_names: *const *const c_char,
        p_enabled_features: *const c_void,
    }

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    struct VkMemoryType {
        property_flags: VkFlags,
        heap_index: u32,
    }

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    struct VkMemoryHeap {
        size: VkDeviceSize,
        flags: VkFlags,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct VkPhysicalDeviceMemoryProperties {
        memory_type_count: u32,
        memory_types: [VkMemoryType; 32],
        memory_heap_count: u32,
        memory_heaps: [VkMemoryHeap; 16],
    }

    impl Default for VkPhysicalDeviceMemoryProperties {
        fn default() -> Self {
            unsafe { std::mem::zeroed() }
        }
    }

    #[repr(C)]
    struct VkShaderModuleCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        code_size: usize,
        p_code: *const u32,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct VkDescriptorSetLayoutBinding {
        binding: u32,
        descriptor_type: i32,
        descriptor_count: u32,
        stage_flags: VkFlags,
        p_immutable_samplers: *const u64,
    }

    #[repr(C)]
    struct VkDescriptorSetLayoutCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        binding_count: u32,
        p_bindings: *const VkDescriptorSetLayoutBinding,
    }

    #[repr(C)]
    struct VkPipelineLayoutCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        set_layout_count: u32,
        p_set_layouts: *const VkDescriptorSetLayout,
        push_constant_range_count: u32,
        p_push_constant_ranges: *const c_void,
    }

    #[repr(C)]
    struct VkPipelineShaderStageCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        stage: VkFlags,
        module: VkShaderModule,
        p_name: *const c_char,
        p_specialization_info: *const c_void,
    }

    #[repr(C)]
    struct VkComputePipelineCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        stage: VkPipelineShaderStageCreateInfo,
        layout: VkPipelineLayout,
        base_pipeline_handle: VkPipeline,
        base_pipeline_index: i32,
    }

    #[repr(C)]
    struct VkBufferCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        size: VkDeviceSize,
        usage: VkFlags,
        sharing_mode: i32,
        queue_family_index_count: u32,
        p_queue_family_indices: *const u32,
    }

    #[repr(C)]
    #[derive(Default)]
    struct VkMemoryRequirements {
        size: VkDeviceSize,
        alignment: VkDeviceSize,
        memory_type_bits: u32,
    }

    #[repr(C)]
    struct VkMemoryAllocateInfo {
        s_type: i32,
        p_next: *const c_void,
        allocation_size: VkDeviceSize,
        memory_type_index: u32,
    }

    #[repr(C)]
    struct VkDescriptorPoolSize {
        descriptor_type: i32,
        descriptor_count: u32,
    }

    #[repr(C)]
    struct VkDescriptorPoolCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        max_sets: u32,
        pool_size_count: u32,
        p_pool_sizes: *const VkDescriptorPoolSize,
    }

    #[repr(C)]
    struct VkDescriptorSetAllocateInfo {
        s_type: i32,
        p_next: *const c_void,
        descriptor_pool: VkDescriptorPool,
        descriptor_set_count: u32,
        p_set_layouts: *const VkDescriptorSetLayout,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct VkDescriptorBufferInfo {
        buffer: VkBuffer,
        offset: VkDeviceSize,
        range: VkDeviceSize,
    }

    #[repr(C)]
    struct VkWriteDescriptorSet {
        s_type: i32,
        p_next: *const c_void,
        dst_set: VkDescriptorSet,
        dst_binding: u32,
        dst_array_element: u32,
        descriptor_count: u32,
        descriptor_type: i32,
        p_image_info: *const c_void,
        p_buffer_info: *const VkDescriptorBufferInfo,
        p_texel_buffer_view: *const u64,
    }

    #[repr(C)]
    struct VkCommandPoolCreateInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        queue_family_index: u32,
    }

    #[repr(C)]
    struct VkCommandBufferAllocateInfo {
        s_type: i32,
        p_next: *const c_void,
        command_pool: VkCommandPool,
        level: i32,
        command_buffer_count: u32,
    }

    #[repr(C)]
    struct VkCommandBufferBeginInfo {
        s_type: i32,
        p_next: *const c_void,
        flags: VkFlags,
        p_inheritance_info: *const c_void,
    }

    #[repr(C)]
    struct VkSubmitInfo {
        s_type: i32,
        p_next: *const c_void,
        wait_semaphore_count: u32,
        p_wait_semaphores: *const u64,
        p_wait_dst_stage_mask: *const VkFlags,
        command_buffer_count: u32,
        p_command_buffers: *const VkCommandBuffer,
        signal_semaphore_count: u32,
        p_signal_semaphores: *const u64,
    }

    type PfnVkGetInstanceProcAddr =
        unsafe extern "C" fn(VkInstance, *const c_char) -> *const c_void;
    type PfnVkCreateInstance = unsafe extern "C" fn(
        *const VkInstanceCreateInfo,
        *const c_void,
        *mut VkInstance,
    ) -> VkResult;
    type PfnVkDestroyInstance = unsafe extern "C" fn(VkInstance, *const c_void);
    type PfnVkEnumeratePhysicalDevices =
        unsafe extern "C" fn(VkInstance, *mut u32, *mut VkPhysicalDevice) -> VkResult;
    type PfnVkGetPhysicalDeviceQueueFamilyProperties =
        unsafe extern "C" fn(VkPhysicalDevice, *mut u32, *mut VkQueueFamilyProperties);
    type PfnVkGetPhysicalDeviceMemoryProperties =
        unsafe extern "C" fn(VkPhysicalDevice, *mut VkPhysicalDeviceMemoryProperties);
    type PfnVkCreateDevice = unsafe extern "C" fn(
        VkPhysicalDevice,
        *const VkDeviceCreateInfo,
        *const c_void,
        *mut VkDevice,
    ) -> VkResult;
    type PfnVkDestroyDevice = unsafe extern "C" fn(VkDevice, *const c_void);
    type PfnVkGetDeviceQueue = unsafe extern "C" fn(VkDevice, u32, u32, *mut VkQueue);
    type PfnVkCreateShaderModule = unsafe extern "C" fn(
        VkDevice,
        *const VkShaderModuleCreateInfo,
        *const c_void,
        *mut VkShaderModule,
    ) -> VkResult;
    type PfnVkDestroyShaderModule =
        unsafe extern "C" fn(VkDevice, VkShaderModule, *const c_void);
    type PfnVkCreateDescriptorSetLayout = unsafe extern "C" fn(
        VkDevice,
        *const VkDescriptorSetLayoutCreateInfo,
        *const c_void,
        *mut VkDescriptorSetLayout,
    ) -> VkResult;
    type PfnVkDestroyDescriptorSetLayout =
        unsafe extern "C" fn(VkDevice, VkDescriptorSetLayout, *const c_void);
    type PfnVkCreatePipelineLayout = unsafe extern "C" fn(
        VkDevice,
        *const VkPipelineLayoutCreateInfo,
        *const c_void,
        *mut VkPipelineLayout,
    ) -> VkResult;
    type PfnVkDestroyPipelineLayout =
        unsafe extern "C" fn(VkDevice, VkPipelineLayout, *const c_void);
    type PfnVkCreateComputePipelines = unsafe extern "C" fn(
        VkDevice,
        VkPipelineCache,
        u32,
        *const VkComputePipelineCreateInfo,
        *const c_void,
        *mut VkPipeline,
    ) -> VkResult;
    type PfnVkDestroyPipeline = unsafe extern "C" fn(VkDevice, VkPipeline, *const c_void);
    type PfnVkCreateBuffer = unsafe extern "C" fn(
        VkDevice,
        *const VkBufferCreateInfo,
        *const c_void,
        *mut VkBuffer,
    ) -> VkResult;
    type PfnVkDestroyBuffer = unsafe extern "C" fn(VkDevice, VkBuffer, *const c_void);
    type PfnVkGetBufferMemoryRequirements =
        unsafe extern "C" fn(VkDevice, VkBuffer, *mut VkMemoryRequirements);
    type PfnVkAllocateMemory = unsafe extern "C" fn(
        VkDevice,
        *const VkMemoryAllocateInfo,
        *const c_void,
        *mut VkDeviceMemory,
    ) -> VkResult;
    type PfnVkFreeMemory = unsafe extern "C" fn(VkDevice, VkDeviceMemory, *const c_void);
    type PfnVkBindBufferMemory =
        unsafe extern "C" fn(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) -> VkResult;
    type PfnVkMapMemory = unsafe extern "C" fn(
        VkDevice,
        VkDeviceMemory,
        VkDeviceSize,
        VkDeviceSize,
        VkFlags,
        *mut *mut c_void,
    ) -> VkResult;
    type PfnVkUnmapMemory = unsafe extern "C" fn(VkDevice, VkDeviceMemory);
    type PfnVkCreateDescriptorPool = unsafe extern "C" fn(
        VkDevice,
        *const VkDescriptorPoolCreateInfo,
        *const c_void,
        *mut VkDescriptorPool,
    ) -> VkResult;
    type PfnVkDestroyDescriptorPool =
        unsafe extern "C" fn(VkDevice, VkDescriptorPool, *const c_void);
    type PfnVkAllocateDescriptorSets = unsafe extern "C" fn(
        VkDevice,
        *const VkDescriptorSetAllocateInfo,
        *mut VkDescriptorSet,
    ) -> VkResult;
    type PfnVkUpdateDescriptorSets = unsafe extern "C" fn(
        VkDevice,
        u32,
        *const VkWriteDescriptorSet,
        u32,
        *const c_void,
    );
    type PfnVkCreateCommandPool = unsafe extern "C" fn(
        VkDevice,
        *const VkCommandPoolCreateInfo,
        *const c_void,
        *mut VkCommandPool,
    ) -> VkResult;
    type PfnVkDestroyCommandPool =
        unsafe extern "C" fn(VkDevice, VkCommandPool, *const c_void);
    type PfnVkAllocateCommandBuffers = unsafe extern "C" fn(
        VkDevice,
        *const VkCommandBufferAllocateInfo,
        *mut VkCommandBuffer,
    ) -> VkResult;
    type PfnVkBeginCommandBuffer =
        unsafe extern "C" fn(VkCommandBuffer, *const VkCommandBufferBeginInfo) -> VkResult;
    type PfnVkEndCommandBuffer = unsafe extern "C" fn(VkCommandBuffer) -> VkResult;
    type PfnVkCmdBindPipeline =
        unsafe extern "C" fn(VkCommandBuffer, i32, VkPipeline);
    type PfnVkCmdBindDescriptorSets = unsafe extern "C" fn(
        VkCommandBuffer,
        i32,
        VkPipelineLayout,
        u32,
        u32,
        *const VkDescriptorSet,
        u32,
        *const u32,
    );
    type PfnVkCmdDispatch = unsafe extern "C" fn(VkCommandBuffer, u32, u32, u32);
    type PfnVkQueueSubmit =
        unsafe extern "C" fn(VkQueue, u32, *const VkSubmitInfo, VkFence) -> VkResult;
    type PfnVkQueueWaitIdle = unsafe extern "C" fn(VkQueue) -> VkResult;

    fn load_proc(
        get_proc: PfnVkGetInstanceProcAddr,
        instance: VkInstance,
        name: &str,
    ) -> Result<*const c_void, String> {
        let cname = CString::new(name).map_err(|_| format!("invalid symbol {name}"))?;
        let ptr = unsafe { get_proc(instance, cname.as_ptr()) };
        if ptr.is_null() {
            Err(format!("missing Vulkan symbol {name}"))
        } else {
            Ok(ptr)
        }
    }

    fn open_vulkan_library() -> Result<*mut c_void, String> {
        let mut candidates: Vec<String> = Vec::new();
        if let Ok(path) = std::env::var("AMDMACGPU_VK_DRIVER_PATH") {
            if !path.trim().is_empty() {
                candidates.push(path);
            }
        }
        candidates.push("libvulkan.1.dylib".to_string());
        candidates.push("libvulkan_radeon.dylib".to_string());
        candidates.push("/usr/local/lib/libvulkan.1.dylib".to_string());
        candidates.push("/opt/homebrew/lib/libvulkan.1.dylib".to_string());

        for cand in candidates {
            if let Ok(cpath) = CString::new(cand.as_str()) {
                let handle = unsafe { dlopen(cpath.as_ptr(), RTLD_NOW | RTLD_LOCAL) };
                if !handle.is_null() {
                    return Ok(handle);
                }
            }
        }
        Err("could not dlopen Vulkan loader or libvulkan_radeon.dylib".to_string())
    }

    fn find_host_visible_memory_type(
        props: &VkPhysicalDeviceMemoryProperties,
        type_bits: u32,
    ) -> Option<u32> {
        let required =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for idx in 0..(props.memory_type_count.min(32)) {
            if (type_bits & (1u32 << idx)) != 0
                && (props.memory_types[idx as usize].property_flags & required) == required
            {
                return Some(idx);
            }
        }
        None
    }

    pub fn execute_jobs(jobs: &mut [VkComputeDispatchJob<'_>]) -> Result<(), String> {
        if jobs.is_empty() {
            return Ok(());
        }
        for job in jobs.iter() {
            if job.spirv.len() < 5 || job.spirv[0] != SPIRV_MAGIC {
                return Err("dispatch job lacks valid Vulkan SPIR-V module".to_string());
            }
        }

        let lib = open_vulkan_library()?;
        let res = unsafe { run_with_library(lib, jobs) };
        unsafe {
            let _ = dlclose(lib);
        }
        res
    }

    unsafe fn run_with_library(
        lib: *mut c_void,
        jobs: &mut [VkComputeDispatchJob<'_>],
    ) -> Result<(), String> {
        let sym = CString::new("vkGetInstanceProcAddr").unwrap();
        let raw_gipa = dlsym(lib, sym.as_ptr());
        if raw_gipa.is_null() {
            return Err("vkGetInstanceProcAddr not found in Vulkan library".to_string());
        }
        let get_proc: PfnVkGetInstanceProcAddr = std::mem::transmute(raw_gipa);

        let create_instance: PfnVkCreateInstance =
            std::mem::transmute(load_proc(get_proc, std::ptr::null_mut(), "vkCreateInstance")?);

        let app_name = CString::new("AMDMacGPUMetal").unwrap();
        let app_info = VkApplicationInfo {
            s_type: VK_STRUCTURE_TYPE_APPLICATION_INFO,
            p_next: std::ptr::null(),
            p_application_name: app_name.as_ptr(),
            application_version: 1,
            p_engine_name: app_name.as_ptr(),
            engine_version: 1,
            api_version: VK_API_VERSION_1_3,
        };
        let inst_ci = VkInstanceCreateInfo {
            s_type: VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
            p_next: std::ptr::null(),
            flags: 0,
            p_application_info: &app_info,
            enabled_layer_count: 0,
            pp_enabled_layer_names: std::ptr::null(),
            enabled_extension_count: 0,
            pp_enabled_extension_names: std::ptr::null(),
        };

        let mut instance: VkInstance = std::ptr::null_mut();
        if create_instance(&inst_ci, std::ptr::null(), &mut instance) != VK_SUCCESS {
            return Err("vkCreateInstance failed".to_string());
        }

        let destroy_instance: PfnVkDestroyInstance =
            std::mem::transmute(load_proc(get_proc, instance, "vkDestroyInstance")?);
        let enum_phys: PfnVkEnumeratePhysicalDevices =
            std::mem::transmute(load_proc(get_proc, instance, "vkEnumeratePhysicalDevices")?);
        let get_qf_props: PfnVkGetPhysicalDeviceQueueFamilyProperties = std::mem::transmute(
            load_proc(get_proc, instance, "vkGetPhysicalDeviceQueueFamilyProperties")?,
        );
        let get_mem_props: PfnVkGetPhysicalDeviceMemoryProperties = std::mem::transmute(
            load_proc(get_proc, instance, "vkGetPhysicalDeviceMemoryProperties")?,
        );
        let create_device: PfnVkCreateDevice =
            std::mem::transmute(load_proc(get_proc, instance, "vkCreateDevice")?);
        let destroy_device: PfnVkDestroyDevice =
            std::mem::transmute(load_proc(get_proc, instance, "vkDestroyDevice")?);
        let get_queue: PfnVkGetDeviceQueue =
            std::mem::transmute(load_proc(get_proc, instance, "vkGetDeviceQueue")?);
        let create_shader: PfnVkCreateShaderModule =
            std::mem::transmute(load_proc(get_proc, instance, "vkCreateShaderModule")?);
        let destroy_shader: PfnVkDestroyShaderModule =
            std::mem::transmute(load_proc(get_proc, instance, "vkDestroyShaderModule")?);
        let create_dsl: PfnVkCreateDescriptorSetLayout =
            std::mem::transmute(load_proc(get_proc, instance, "vkCreateDescriptorSetLayout")?);
        let destroy_dsl: PfnVkDestroyDescriptorSetLayout =
            std::mem::transmute(load_proc(get_proc, instance, "vkDestroyDescriptorSetLayout")?);
        let create_pl: PfnVkCreatePipelineLayout =
            std::mem::transmute(load_proc(get_proc, instance, "vkCreatePipelineLayout")?);
        let destroy_pl: PfnVkDestroyPipelineLayout =
            std::mem::transmute(load_proc(get_proc, instance, "vkDestroyPipelineLayout")?);
        let create_pipe: PfnVkCreateComputePipelines =
            std::mem::transmute(load_proc(get_proc, instance, "vkCreateComputePipelines")?);
        let destroy_pipe: PfnVkDestroyPipeline =
            std::mem::transmute(load_proc(get_proc, instance, "vkDestroyPipeline")?);
        let create_buf: PfnVkCreateBuffer =
            std::mem::transmute(load_proc(get_proc, instance, "vkCreateBuffer")?);
        let destroy_buf: PfnVkDestroyBuffer =
            std::mem::transmute(load_proc(get_proc, instance, "vkDestroyBuffer")?);
        let get_buf_req: PfnVkGetBufferMemoryRequirements =
            std::mem::transmute(load_proc(get_proc, instance, "vkGetBufferMemoryRequirements")?);
        let alloc_mem: PfnVkAllocateMemory =
            std::mem::transmute(load_proc(get_proc, instance, "vkAllocateMemory")?);
        let free_mem: PfnVkFreeMemory =
            std::mem::transmute(load_proc(get_proc, instance, "vkFreeMemory")?);
        let bind_buf_mem: PfnVkBindBufferMemory =
            std::mem::transmute(load_proc(get_proc, instance, "vkBindBufferMemory")?);
        let map_mem: PfnVkMapMemory =
            std::mem::transmute(load_proc(get_proc, instance, "vkMapMemory")?);
        let unmap_mem: PfnVkUnmapMemory =
            std::mem::transmute(load_proc(get_proc, instance, "vkUnmapMemory")?);
        let create_dpool: PfnVkCreateDescriptorPool =
            std::mem::transmute(load_proc(get_proc, instance, "vkCreateDescriptorPool")?);
        let destroy_dpool: PfnVkDestroyDescriptorPool =
            std::mem::transmute(load_proc(get_proc, instance, "vkDestroyDescriptorPool")?);
        let alloc_dsets: PfnVkAllocateDescriptorSets =
            std::mem::transmute(load_proc(get_proc, instance, "vkAllocateDescriptorSets")?);
        let update_dsets: PfnVkUpdateDescriptorSets =
            std::mem::transmute(load_proc(get_proc, instance, "vkUpdateDescriptorSets")?);
        let create_cpool: PfnVkCreateCommandPool =
            std::mem::transmute(load_proc(get_proc, instance, "vkCreateCommandPool")?);
        let destroy_cpool: PfnVkDestroyCommandPool =
            std::mem::transmute(load_proc(get_proc, instance, "vkDestroyCommandPool")?);
        let alloc_cbufs: PfnVkAllocateCommandBuffers =
            std::mem::transmute(load_proc(get_proc, instance, "vkAllocateCommandBuffers")?);
        let begin_cbuf: PfnVkBeginCommandBuffer =
            std::mem::transmute(load_proc(get_proc, instance, "vkBeginCommandBuffer")?);
        let end_cbuf: PfnVkEndCommandBuffer =
            std::mem::transmute(load_proc(get_proc, instance, "vkEndCommandBuffer")?);
        let cmd_bind_pipe: PfnVkCmdBindPipeline =
            std::mem::transmute(load_proc(get_proc, instance, "vkCmdBindPipeline")?);
        let cmd_bind_dsets: PfnVkCmdBindDescriptorSets =
            std::mem::transmute(load_proc(get_proc, instance, "vkCmdBindDescriptorSets")?);
        let cmd_dispatch: PfnVkCmdDispatch =
            std::mem::transmute(load_proc(get_proc, instance, "vkCmdDispatch")?);
        let queue_submit: PfnVkQueueSubmit =
            std::mem::transmute(load_proc(get_proc, instance, "vkQueueSubmit")?);
        let queue_wait_idle: PfnVkQueueWaitIdle =
            std::mem::transmute(load_proc(get_proc, instance, "vkQueueWaitIdle")?);

        let mut dev_count = 0u32;
        if enum_phys(instance, &mut dev_count, std::ptr::null_mut()) != VK_SUCCESS || dev_count == 0
        {
            destroy_instance(instance, std::ptr::null());
            return Err("no Vulkan physical devices available".to_string());
        }
        let mut phys_devs = vec![std::ptr::null_mut(); dev_count as usize];
        if enum_phys(instance, &mut dev_count, phys_devs.as_mut_ptr()) != VK_SUCCESS {
            destroy_instance(instance, std::ptr::null());
            return Err("vkEnumeratePhysicalDevices failed".to_string());
        }
        let phys = phys_devs[0];

        let mut qf_count = 0u32;
        get_qf_props(phys, &mut qf_count, std::ptr::null_mut());
        let mut qfs = vec![VkQueueFamilyProperties::default(); qf_count as usize];
        get_qf_props(phys, &mut qf_count, qfs.as_mut_ptr());
        let Some(qf_idx) = qfs
            .iter()
            .position(|q| (q.queue_flags & VK_QUEUE_COMPUTE_BIT) != 0)
            .map(|i| i as u32)
        else {
            destroy_instance(instance, std::ptr::null());
            return Err("selected Vulkan GPU exposes no compute queue family".to_string());
        };

        let mut mem_props = VkPhysicalDeviceMemoryProperties::default();
        get_mem_props(phys, &mut mem_props);

        let priority = 1.0f32;
        let qci = VkDeviceQueueCreateInfo {
            s_type: VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            p_next: std::ptr::null(),
            flags: 0,
            queue_family_index: qf_idx,
            queue_count: 1,
            p_queue_priorities: &priority,
        };
        let dci = VkDeviceCreateInfo {
            s_type: VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
            p_next: std::ptr::null(),
            flags: 0,
            queue_create_info_count: 1,
            p_queue_create_infos: &qci,
            enabled_layer_count: 0,
            pp_enabled_layer_names: std::ptr::null(),
            enabled_extension_count: 0,
            pp_enabled_extension_names: std::ptr::null(),
            p_enabled_features: std::ptr::null(),
        };

        let mut device: VkDevice = std::ptr::null_mut();
        if create_device(phys, &dci, std::ptr::null(), &mut device) != VK_SUCCESS {
            destroy_instance(instance, std::ptr::null());
            return Err("vkCreateDevice failed".to_string());
        }

        let mut queue: VkQueue = std::ptr::null_mut();
        get_queue(device, qf_idx, 0, &mut queue);

        let cp_ci = VkCommandPoolCreateInfo {
            s_type: VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            p_next: std::ptr::null(),
            flags: 0,
            queue_family_index: qf_idx,
        };
        let mut cmd_pool: VkCommandPool = 0;
        if create_cpool(device, &cp_ci, std::ptr::null(), &mut cmd_pool) != VK_SUCCESS {
            destroy_device(device, std::ptr::null());
            destroy_instance(instance, std::ptr::null());
            return Err("vkCreateCommandPool failed".to_string());
        }

        let mut run_result = Ok(());

        for job in jobs.iter_mut() {
            let entry_c = match CString::new(job.entry_point) {
                Ok(c) => c,
                Err(_) => {
                    run_result = Err("invalid SPIR-V entry point name".to_string());
                    break;
                }
            };

            let sm_ci = VkShaderModuleCreateInfo {
                s_type: VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                p_next: std::ptr::null(),
                flags: 0,
                code_size: job.spirv.len() * 4,
                p_code: job.spirv.as_ptr(),
            };
            let mut shader_mod: VkShaderModule = 0;
            if create_shader(device, &sm_ci, std::ptr::null(), &mut shader_mod) != VK_SUCCESS {
                run_result = Err("vkCreateShaderModule failed".to_string());
                break;
            }

            let bindings: Vec<VkDescriptorSetLayoutBinding> = job
                .buffers
                .iter()
                .map(|b| VkDescriptorSetLayoutBinding {
                    binding: b.binding,
                    descriptor_type: VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    descriptor_count: 1,
                    stage_flags: VK_SHADER_STAGE_COMPUTE_BIT,
                    p_immutable_samplers: std::ptr::null(),
                })
                .collect();

            let dsl_ci = VkDescriptorSetLayoutCreateInfo {
                s_type: VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                p_next: std::ptr::null(),
                flags: 0,
                binding_count: bindings.len() as u32,
                p_bindings: bindings.as_ptr(),
            };
            let mut dsl: VkDescriptorSetLayout = 0;
            if create_dsl(device, &dsl_ci, std::ptr::null(), &mut dsl) != VK_SUCCESS {
                destroy_shader(device, shader_mod, std::ptr::null());
                run_result = Err("vkCreateDescriptorSetLayout failed".to_string());
                break;
            }

            let pl_ci = VkPipelineLayoutCreateInfo {
                s_type: VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                p_next: std::ptr::null(),
                flags: 0,
                set_layout_count: 1,
                p_set_layouts: &dsl,
                push_constant_range_count: 0,
                p_push_constant_ranges: std::ptr::null(),
            };
            let mut pipe_layout: VkPipelineLayout = 0;
            if create_pl(device, &pl_ci, std::ptr::null(), &mut pipe_layout) != VK_SUCCESS {
                destroy_dsl(device, dsl, std::ptr::null());
                destroy_shader(device, shader_mod, std::ptr::null());
                run_result = Err("vkCreatePipelineLayout failed".to_string());
                break;
            }

            let cp_stage = VkPipelineShaderStageCreateInfo {
                s_type: VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                p_next: std::ptr::null(),
                flags: 0,
                stage: VK_SHADER_STAGE_COMPUTE_BIT,
                module: shader_mod,
                p_name: entry_c.as_ptr(),
                p_specialization_info: std::ptr::null(),
            };
            let pipe_ci = VkComputePipelineCreateInfo {
                s_type: VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                p_next: std::ptr::null(),
                flags: 0,
                stage: cp_stage,
                layout: pipe_layout,
                base_pipeline_handle: 0,
                base_pipeline_index: -1,
            };
            let mut pipeline: VkPipeline = 0;
            if create_pipe(device, 0, 1, &pipe_ci, std::ptr::null(), &mut pipeline) != VK_SUCCESS {
                destroy_pl(device, pipe_layout, std::ptr::null());
                destroy_dsl(device, dsl, std::ptr::null());
                destroy_shader(device, shader_mod, std::ptr::null());
                run_result = Err("vkCreateComputePipelines failed".to_string());
                break;
            }

            // Allocate and upload bound storage buffers
            let mut vk_bufs: Vec<(VkBuffer, VkDeviceMemory, usize)> = Vec::new();
            let mut buf_ok = true;
            for b in job.buffers.iter() {
                let sz = (b.data.len() as VkDeviceSize).max(4);
                let bci = VkBufferCreateInfo {
                    s_type: VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                    p_next: std::ptr::null(),
                    flags: 0,
                    size: sz,
                    usage: VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                    sharing_mode: VK_SHARING_MODE_EXCLUSIVE,
                    queue_family_index_count: 0,
                    p_queue_family_indices: std::ptr::null(),
                };
                let mut vk_b: VkBuffer = 0;
                if create_buf(device, &bci, std::ptr::null(), &mut vk_b) != VK_SUCCESS {
                    buf_ok = false;
                    break;
                }
                let mut req = VkMemoryRequirements::default();
                get_buf_req(device, vk_b, &mut req);
                let Some(mem_idx) = find_host_visible_memory_type(&mem_props, req.memory_type_bits)
                else {
                    destroy_buf(device, vk_b, std::ptr::null());
                    buf_ok = false;
                    break;
                };
                let mai = VkMemoryAllocateInfo {
                    s_type: VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                    p_next: std::ptr::null(),
                    allocation_size: req.size,
                    memory_type_index: mem_idx,
                };
                let mut vk_m: VkDeviceMemory = 0;
                if alloc_mem(device, &mai, std::ptr::null(), &mut vk_m) != VK_SUCCESS {
                    destroy_buf(device, vk_b, std::ptr::null());
                    buf_ok = false;
                    break;
                }
                if bind_buf_mem(device, vk_b, vk_m, 0) != VK_SUCCESS {
                    free_mem(device, vk_m, std::ptr::null());
                    destroy_buf(device, vk_b, std::ptr::null());
                    buf_ok = false;
                    break;
                }
                let mut mapped: *mut c_void = std::ptr::null_mut();
                if map_mem(device, vk_m, 0, VK_WHOLE_SIZE, 0, &mut mapped) != VK_SUCCESS {
                    free_mem(device, vk_m, std::ptr::null());
                    destroy_buf(device, vk_b, std::ptr::null());
                    buf_ok = false;
                    break;
                }
                if !b.data.is_empty() {
                    std::ptr::copy_nonoverlapping(b.data.as_ptr(), mapped.cast::<u8>(), b.data.len());
                }
                unmap_mem(device, vk_m);
                vk_bufs.push((vk_b, vk_m, b.data.len()));
            }

            let mut dpool: VkDescriptorPool = 0;
            if buf_ok {
                let pool_size = VkDescriptorPoolSize {
                    descriptor_type: VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    descriptor_count: (vk_bufs.len() as u32).max(1),
                };
                let dp_ci = VkDescriptorPoolCreateInfo {
                    s_type: VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                    p_next: std::ptr::null(),
                    flags: 0,
                    max_sets: 1,
                    pool_size_count: 1,
                    p_pool_sizes: &pool_size,
                };
                if create_dpool(device, &dp_ci, std::ptr::null(), &mut dpool) != VK_SUCCESS {
                    buf_ok = false;
                }
            }

            let mut dset: VkDescriptorSet = 0;
            if buf_ok {
                let ds_ai = VkDescriptorSetAllocateInfo {
                    s_type: VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                    p_next: std::ptr::null(),
                    descriptor_pool: dpool,
                    descriptor_set_count: 1,
                    p_set_layouts: &dsl,
                };
                if alloc_dsets(device, &ds_ai, &mut dset) != VK_SUCCESS {
                    buf_ok = false;
                }
            }

            if buf_ok && !vk_bufs.is_empty() {
                let infos: Vec<VkDescriptorBufferInfo> = vk_bufs
                    .iter()
                    .enumerate()
                    .map(|(idx, (vb, _, _))| VkDescriptorBufferInfo {
                        buffer: *vb,
                        offset: job.buffers[idx].offset,
                        range: VK_WHOLE_SIZE,
                    })
                    .collect();
                let writes: Vec<VkWriteDescriptorSet> = infos
                    .iter()
                    .enumerate()
                    .map(|(idx, bi)| VkWriteDescriptorSet {
                        s_type: VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                        p_next: std::ptr::null(),
                        dst_set: dset,
                        dst_binding: job.buffers[idx].binding,
                        dst_array_element: 0,
                        descriptor_count: 1,
                        descriptor_type: VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                        p_image_info: std::ptr::null(),
                        p_buffer_info: bi,
                        p_texel_buffer_view: std::ptr::null(),
                    })
                    .collect();
                update_dsets(device, writes.len() as u32, writes.as_ptr(), 0, std::ptr::null());
            }

            if buf_ok {
                let cb_ai = VkCommandBufferAllocateInfo {
                    s_type: VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                    p_next: std::ptr::null(),
                    command_pool: cmd_pool,
                    level: VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                    command_buffer_count: 1,
                };
                let mut cb: VkCommandBuffer = std::ptr::null_mut();
                let begin_info = VkCommandBufferBeginInfo {
                    s_type: VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                    p_next: std::ptr::null(),
                    flags: VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
                    p_inheritance_info: std::ptr::null(),
                };
                if alloc_cbufs(device, &cb_ai, &mut cb) == VK_SUCCESS
                    && begin_cbuf(cb, &begin_info) == VK_SUCCESS
                {
                    cmd_bind_pipe(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
                    if !vk_bufs.is_empty() {
                        cmd_bind_dsets(
                            cb,
                            VK_PIPELINE_BIND_POINT_COMPUTE,
                            pipe_layout,
                            0,
                            1,
                            &dset,
                            0,
                            std::ptr::null(),
                        );
                    }
                    cmd_dispatch(
                        cb,
                        job.group_count[0],
                        job.group_count[1],
                        job.group_count[2],
                    );
                    if end_cbuf(cb) == VK_SUCCESS {
                        let submit = VkSubmitInfo {
                            s_type: VK_STRUCTURE_TYPE_SUBMIT_INFO,
                            p_next: std::ptr::null(),
                            wait_semaphore_count: 0,
                            p_wait_semaphores: std::ptr::null(),
                            p_wait_dst_stage_mask: std::ptr::null(),
                            command_buffer_count: 1,
                            p_command_buffers: &cb,
                            signal_semaphore_count: 0,
                            p_signal_semaphores: std::ptr::null(),
                        };
                        if queue_submit(queue, 1, &submit, 0) != VK_SUCCESS
                            || queue_wait_idle(queue) != VK_SUCCESS
                        {
                            buf_ok = false;
                        }
                    } else {
                        buf_ok = false;
                    }
                } else {
                    buf_ok = false;
                }
            }

            // Copy results back into Metal buffer contents
            if buf_ok {
                for (idx, (_, vk_m, len)) in vk_bufs.iter().enumerate() {
                    if *len == 0 {
                        continue;
                    }
                    let mut mapped: *mut c_void = std::ptr::null_mut();
                    if map_mem(device, *vk_m, 0, VK_WHOLE_SIZE, 0, &mut mapped) == VK_SUCCESS {
                        std::ptr::copy_nonoverlapping(
                            mapped.cast::<u8>(),
                            job.buffers[idx].data.as_mut_ptr(),
                            *len,
                        );
                        unmap_mem(device, *vk_m);
                    }
                }
            }

            if dpool != 0 {
                destroy_dpool(device, dpool, std::ptr::null());
            }
            for (vk_b, vk_m, _) in vk_bufs {
                destroy_buf(device, vk_b, std::ptr::null());
                free_mem(device, vk_m, std::ptr::null());
            }
            destroy_pipe(device, pipeline, std::ptr::null());
            destroy_pl(device, pipe_layout, std::ptr::null());
            destroy_dsl(device, dsl, std::ptr::null());
            destroy_shader(device, shader_mod, std::ptr::null());

            if !buf_ok {
                run_result = Err("Vulkan compute dispatch execution failed".to_string());
                break;
            }
        }

        destroy_cpool(device, cmd_pool, std::ptr::null());
        destroy_device(device, std::ptr::null());
        destroy_instance(instance, std::ptr::null());
        run_result
    }
}

pub fn execute_compute_dispatches(jobs: &mut [VkComputeDispatchJob<'_>]) -> Result<(), String> {
    #[cfg(unix)]
    {
        vulkan_abi::execute_jobs(jobs)
    }
    #[cfg(not(unix))]
    {
        let _ = jobs;
        Err("dynamic Vulkan loader requires a Unix/Darwin host".to_string())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn extracts_glcompute_entry_point_from_spirv() {
        // Synthetic SPIR-V header + OpEntryPoint GLCompute %1 "vector_add_f32"
        let name = b"vector_add_f32\0\0"; // 16 bytes = 4 words
        let mut words = vec![
            SPIRV_MAGIC,
            0x0001_0600,
            0,
            16,
            0,
            ((3 + 4) << 16) | SPIRV_OP_ENTRY_POINT,
            SPIRV_EXEC_MODEL_GLCOMPUTE,
            1,
        ];
        for chunk in name.chunks_exact(4) {
            words.push(u32::from_le_bytes(chunk.try_into().unwrap()));
        }

        assert_eq!(
            extract_spirv_compute_entry_point(&words).as_deref(),
            Some("vector_add_f32")
        );
        assert_eq!(extract_spirv_compute_entry_point(&[0u32; 4]), None);
    }
}
