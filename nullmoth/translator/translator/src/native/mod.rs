mod air_text;
mod async_copy;
mod cfg;
#[cfg(test)]
mod cfg_testkit;
mod constfold;
mod atomicrmw_text;
mod diagnostics;
mod dynamic_memcpy;
mod emitter;
mod emit_tiers;
mod imageblock;
mod inline;
mod local_field_forward;

/// The whole-module inline the emitter uses for an unmodeled placeholder, for a caller outside the emitter: the
/// ray-query lowering runs after emission and sees the same shape only there.
pub(crate) fn inline_all_internal_calls_for_retry(san_ll: &str) -> Option<String> {
    let out = inline::inline_all_internal_calls(san_ll)
        .or_else(|| inline::inline_all_internal_calls_ungated(san_ll))
        .map(|inlined| local_field_forward::forward_local_pointer_fields(&inlined).unwrap_or(inlined));
    if let (Some(path), Some(text)) = (std::env::var_os("NVMTL_INLINE_RETRY_DUMP"), out.as_ref()) {
        let _ = std::fs::write(path, text);
    }
    out
}
mod inline_sampler;
mod sampler_table;
pub(crate) mod ir;
mod lex;
mod module_reuse;
mod opaque_image_select;
mod owned_cfg;
mod parse;
mod private_vector_word;
mod psb;
mod ptr_phi_load;
mod ptr_table_offsets;
mod psb_value_select;
pub(crate) mod ray_intersection;
mod reloop_nest;
mod relooper;
mod render;
mod render_command;
mod rewrites;
mod vec_scalar_merge;
mod atomic_image_format;
mod copy_memory_logical;
mod stencil_export;
mod punned_access_chain;
mod short_access_chain;
mod wg_atomic;

mod tir;
mod cl_constant;
mod texture_handle_loads;

use crate::spirv_module::Instruction;
use crate::spirv_module::Module;
use crate::spirv_module::Operand;
/// OpenCL's native_* math (`@air.native_sin.f32` ...) as AIR's fast_* forms, which the emitter implements: the same
/// relaxed-precision functions under the names Metal uses. (Was a regular expression in the Metal plugin, run on every
/// module it handed over.)
const AIR_NATIVE_MATH: [&str; 12] = ["powr", "exp2", "exp10", "exp", "log2", "log10", "log", "sin", "cos", "tan", "rsqrt", "sqrt"];
fn air_native_math_as_fast(text: &str) -> std::borrow::Cow<'_, str> {
    if !text.contains("@air.native_") {
        return std::borrow::Cow::Borrowed(text);
    }
    let mut out = text.to_string();
    for name in AIR_NATIVE_MATH {
        let from = format!("@air.native_{name}.");
        if out.contains(&from) {
            out = out.replace(&from, &format!("@air.fast_{name}."));
        }
    }
    std::borrow::Cow::Owned(out)
}
pub(crate) fn lower_air_text(san_ll: &str) -> std::borrow::Cow<'_, str> {
    module_reuse::lowered(san_ll, lower_air_text_uncached)
}

fn lower_air_text_uncached(san_ll: &str) -> std::borrow::Cow<'_, str> {
    // rtopt4: curves, user IDs and primitive data through the acceleration structure header (rt_runtime)
    if let Some(rt) = crate::rt_runtime::rewrite_text(san_ll) {
        return std::borrow::Cow::Owned(lower_air_text_owned(rt));
    }
    // nm29 (839327f): program-scope sampler tables become constexpr samplers chosen by index; a module without one is
    // not copied
    if let std::borrow::Cow::Owned(lowered) = sampler_table::lower_global_sampler_tables(san_ll) {
        return std::borrow::Cow::Owned(lower_air_text_owned(lowered));
    }
    // then (nm266, before every other text step): older toolchains write a constexpr sampler as an integer in the call, which reflection and the sampler pass
    // only know in the metadata form
    match inline_sampler::lower_inline_sampler_constants(san_ll) {
        std::borrow::Cow::Borrowed(borrowed) => lower_air_text_rest(borrowed),
        std::borrow::Cow::Owned(owned) => {
            std::borrow::Cow::Owned(lower_air_text_rest(&owned).into_owned())
        }
    }
}

fn lower_air_text_rest(san_ll: &str) -> std::borrow::Cow<'_, str> {
    // GPU-encoded indirect command buffers: render_command writes become stores into the plugin's slot records
    if let std::borrow::Cow::Owned(lowered) = render_command::lower_render_commands(san_ll) {
        return std::borrow::Cow::Owned(lower_air_text_owned(lowered));
    }
    let native = air_native_math_as_fast(san_ll);
    if let std::borrow::Cow::Owned(rewritten) = native {
        // (lower_air_text_owned's inline-sampler step finds the metadata form here and leaves the text as it is)
        return std::borrow::Cow::Owned(lower_air_text_owned(rewritten));
    }
    let lowered = match cl_constant::lower_cl_constant_args(san_ll) {
        std::borrow::Cow::Borrowed(borrowed) => async_copy::lower_simdgroup_async_copy(borrowed),
        std::borrow::Cow::Owned(owned) => std::borrow::Cow::Owned(async_copy::lower_simdgroup_async_copy_owned(owned)),
    };
    let lowered = match lowered {
        std::borrow::Cow::Borrowed(borrowed) => {
            dynamic_memcpy::lower_dynamic_length_memcpy(borrowed)
        }
        std::borrow::Cow::Owned(owned) => {
            std::borrow::Cow::Owned(dynamic_memcpy::lower_dynamic_length_memcpy_owned(owned))
        }
    };
    let lowered = match lowered {
        std::borrow::Cow::Borrowed(borrowed) => atomicrmw_text::lower_raw_atomicrmw(borrowed),
        std::borrow::Cow::Owned(owned) => {
            std::borrow::Cow::Owned(atomicrmw_text::lower_raw_atomicrmw_owned(owned))
        }
    };
    // a private table of pointers into one buffer cannot live in Function memory, so it keeps indices
    let lowered = match lowered {
        std::borrow::Cow::Borrowed(borrowed) => ptr_table_offsets::offset_pointer_tables(borrowed),
        std::borrow::Cow::Owned(owned) => {
            std::borrow::Cow::Owned(ptr_table_offsets::offset_pointer_tables_owned(owned))
        }
    };
    // a Function-storage pointer phi has no legal form under Logical addressing, so the input is rewritten
    // instead: the phi's single load is hoisted into each predecessor and the phi carries the VALUES
    // NVMTL_NO_PTR_PHI_LOAD=1 skips this rewrite (diagnostic: it changes 46 Cyberpunk material shaders against the
    // translator that renders the game correctly).
    let lowered = if std::env::var_os("NVMTL_NO_PTR_PHI_LOAD").is_some() {
        lowered
    } else { match lowered {
        std::borrow::Cow::Borrowed(borrowed) => ptr_phi_load::sink_pointer_phi_loads(borrowed),
        std::borrow::Cow::Owned(owned) => {
            std::borrow::Cow::Owned(ptr_phi_load::sink_pointer_phi_loads_owned(owned))
        }
    } };
    let lowered = match lowered {
        std::borrow::Cow::Borrowed(borrowed) => inline::forward_builder_pointer_fields(borrowed),
        std::borrow::Cow::Owned(owned) => match inline::forward_builder_pointer_fields(&owned) {
            std::borrow::Cow::Borrowed(_) => std::borrow::Cow::Owned(owned),
            std::borrow::Cow::Owned(forwarded) => std::borrow::Cow::Owned(forwarded),
        },
    };
    // a texture or sampler loaded as its 64-bit resource ID (WebKit's WGSL) is loaded as the handle Metal's own
    // compiler loads, the form reflection and the emitter know
    match lowered {
        std::borrow::Cow::Borrowed(borrowed) => texture_handle_loads::fold_texture_handle_loads(borrowed),
        std::borrow::Cow::Owned(owned) => match texture_handle_loads::fold_texture_handle_loads(&owned) {
            std::borrow::Cow::Borrowed(_) => std::borrow::Cow::Owned(owned),
            std::borrow::Cow::Owned(folded) => std::borrow::Cow::Owned(folded),
        },
    }
}

pub(crate) fn lower_air_text_owned(san_ll: String) -> String {
    let san_ll = crate::rt_runtime::rewrite_text(&san_ll).unwrap_or(san_ll);
    let san_ll = render_command::lower_render_commands_owned(san_ll);
    // nm29 (839327f): program-scope sampler tables become constexpr samplers chosen by index
    let san_ll = match sampler_table::lower_global_sampler_tables(&san_ll) {
        std::borrow::Cow::Borrowed(_) => san_ll,
        std::borrow::Cow::Owned(lowered) => lowered,
    };
    let san_ll = match inline_sampler::lower_inline_sampler_constants(&san_ll) {
        std::borrow::Cow::Borrowed(_) => san_ll,
        std::borrow::Cow::Owned(lowered) => lowered,
    };
    let san_ll = match air_native_math_as_fast(&san_ll) {
        std::borrow::Cow::Borrowed(_) => san_ll,
        std::borrow::Cow::Owned(rewritten) => rewritten,
    };
    let lowered = ptr_phi_load::sink_pointer_phi_loads_owned(ptr_table_offsets::offset_pointer_tables_owned(atomicrmw_text::lower_raw_atomicrmw_owned(
        dynamic_memcpy::lower_dynamic_length_memcpy_owned(async_copy::lower_simdgroup_async_copy_owned(
            match cl_constant::lower_cl_constant_args(&san_ll) {
                std::borrow::Cow::Borrowed(_) => san_ll,
                std::borrow::Cow::Owned(lowered) => lowered,
            },
        )),
    )));
    let lowered = match inline::forward_builder_pointer_fields(&lowered) {
        std::borrow::Cow::Borrowed(_) => lowered,
        std::borrow::Cow::Owned(forwarded) => forwarded,
    };
    match texture_handle_loads::fold_texture_handle_loads(&lowered) {
        std::borrow::Cow::Borrowed(_) => lowered,
        std::borrow::Cow::Owned(folded) => folded,
    }
}
pub use diagnostics::{
    cond_other_witness_report, irreducible_region_report, param_pointee_check,
    straddle_region_report, straddle_witness_report, structured_reject_loop_classes,
    structured_reject_reasons, tir_gep_pointee_report, tir_pointee_check, tir_self_check,
    tir_storage_check, tir_structured_self_check, ParamPointeeStats, PointeeCheckStats,
    StorageCheckStats, TirCheckStats,
};
#[cfg(test)]
pub(in crate::native) use emit_tiers::emit_vulkan_spirv_from_typed_blocks;
pub use emit_tiers::{
    emit_vulkan_spirv, emit_vulkan_spirv_all_buffers_raw, emit_vulkan_spirv_all_buffers_raw_bda,
    emit_vulkan_spirv_all_buffers_raw_relooper_feed,
    emit_vulkan_spirv_all_buffers_raw_with_workgroup,
    emit_vulkan_spirv_with_primitive_phi_metadata,
};
pub(crate) use emit_tiers::{
    emit_vulkan_spirv_all_buffers_raw_bda_with_sidecar,
    emit_vulkan_spirv_all_buffers_raw_relooper_feed_with_sidecar,
    emit_vulkan_spirv_all_buffers_raw_with_sidecar,
    emit_vulkan_spirv_all_buffers_raw_with_workgroup_sidecar, emit_vulkan_spirv_with_outcome,
    emit_vulkan_spirv_with_sidecar,
};
use emitter::Emitter;
use ir::LlModule;

pub(crate) fn inline_direct_function_pointer_consumers(
    san_ll: &str,
    direct_functions: &crate::fxhash::HashSet<String>,
) -> String {
    inline::inline_direct_function_pointer_consumers(san_ll, direct_functions)
}

pub(crate) use owned_cfg::{
    owned_module_failure, owned_module_failures, scalar_width_capability, OwnedModuleFailure,
};
pub(crate) use parse::{
    parse_return_type as parse_llvm_return_type, parse_type_prefix as parse_llvm_type_prefix,
};
pub(crate) use rewrites::close_private_vector_word_views_module;
#[cfg(test)]
pub(crate) use rewrites::{address_construction_count, reset_address_construction_counts};
pub(crate) use rewrites::{
    close_inlined_bda_pointer_tables_module, construct_cfg_functions_module,
    construct_interface_cross_binding_pointer_merges_module,
    construct_interface_cross_binding_pointer_phis_module,
    construct_interface_cross_binding_pointer_values_module, construct_opaque_image_selects_module,
    construct_atomic_storage_image_formats_module,
    split_mismatched_copy_memory_module,
    construct_physical_atomic_pointer_lvalues_module, construct_workgroup_atomic_floats_module,
    descend_aggregate_atomic_pointers_module,
    eliminate_dead_pointer_values_module, eliminate_dead_values_module,
    lower_unobserved_bda_aggregate_pointer_fields_module, prune_constant_branches_module,
    prune_constant_cfg_module_if_changed, prune_unused_null_and_undef_constants_module,
    unowned_selection_header_labels,
};
use crate::fxhash::{HashMap, HashSet};
pub use rewrites::{BOUNDED_RELOOPER_MAX_BLOCKS, CFG_EMIT_RELOOPER_MAX_BLOCKS};
use spirv::{Capability, Op, StorageClass, Word};

fn add_native_module_capabilities(module: &mut Module) {
    crate::spirv_variable_ptr::lower_storage_buffer_pointer_phis(module);
    crate::spirv_variable_ptr::lower_zero_base_storage_buffer_ptr_access_chains(module);
    let (has_storage_buffer_pointer_merge, has_other_pointer_merge) =
        crate::spirv_variable_ptr::variable_pointer_requirement(module);
    module
        .capabilities
        .retain(|inst| match inst.operands.as_slice() {
            [Operand::Capability(Capability::VariablePointersStorageBuffer)] => {
                has_storage_buffer_pointer_merge
            }
            [Operand::Capability(Capability::VariablePointers)] => has_other_pointer_merge,
            _ => true,
        });
    if has_storage_buffer_pointer_merge {
        require_capability(module, Capability::VariablePointersStorageBuffer);
    }
    if has_other_pointer_merge {
        require_capability(module, Capability::VariablePointers);
    }
}

fn require_capability(module: &mut Module, capability: Capability) {
    if module.capabilities.iter().any(|inst| {
        matches!(
            inst.operands.as_slice(),
            [Operand::Capability(existing)] if *existing == capability
        )
    }) {
        return;
    }
    module.capabilities.push(Instruction::new(
        Op::Capability,
        None,
        None,
        vec![Operand::Capability(capability)],
    ));
}

pub use module_reuse::with_module_reuse;
pub(crate) use module_reuse::stage_meta as reuse_stage_meta;

#[cfg(test)]
mod tests;

pub(crate) fn requires_device_address_model_for_source(
    san_ll: &str,
    kern: Option<&crate::meta::KernMeta>,
    entry: Option<&str>,
) -> bool {
    let lowered = lower_air_text(san_ll);
    let merged = vec_scalar_merge::lower_vector_scalar_pointer_merge(&lowered);
    let consumers = inline::inline_pointer_select_consumers(&merged, entry);
    let parsed = ir::LlModule::parse_with_stage_meta(&consumers.source, kern, entry).ok();
    let requires = parsed
        .as_ref()
        .is_some_and(emit_tiers::requires_device_address_model);
    module_reuse::store(san_ll, entry, consumers.source, consumers.requires_relooper, parsed, kern);
    requires
}

/// See inline::inline_and_forward_object_fields: the retry form of a module that failed as written.
pub(crate) fn inline_and_forward_object_fields(san_ll: &str) -> Option<String> {
    inline::inline_and_forward_object_fields(san_ll)
}

/// See stencil_export: a fragment stencil export lowered to a per-bit discard the driver replays.
pub(crate) fn lower_stencil_export_module(module: &mut crate::spirv_module::Module) -> bool {
    stencil_export::lower_stencil_export(module)
}

#[cfg(test)]
mod air_native_math_tests {
    #[test]
    fn opencl_native_math_becomes_air_fast_math() {
        let text = "%a = tail call fast float @air.native_exp.f32(float %x)\n%b = tail call fast float @air.native_exp2.f32(float %a)\n\
                    %c = call <4 x float> @air.native_rsqrt.v4f32(<4 x float> %v)\n%d = call float @air.native_divide.f32(float %a, float %b)";
        let out = super::air_native_math_as_fast(text);
        assert!(out.contains("@air.fast_exp.f32") && out.contains("@air.fast_exp2.f32") && out.contains("@air.fast_rsqrt.v4f32"));
        assert!(out.contains("@air.native_divide.f32"), "only the functions the emitter has fast forms of are renamed");
        assert!(matches!(super::air_native_math_as_fast("@air.fast_sin.f32"), std::borrow::Cow::Borrowed(_)));
    }
}

/// See short_access_chain: an access chain that stops short of its result pointee by first-member descent only.
pub(crate) fn decay_short_access_chains_module(module: &mut crate::spirv_module::Module) -> usize {
    short_access_chain::decay_short_access_chains(module)
}

/// See punned_access_chain: a chain landing on a member whose scalar type differs from its result pointee.
pub(crate) fn retype_punned_access_chains_module(module: &mut crate::spirv_module::Module) -> usize {
    punned_access_chain::retype_punned_access_chains(module)
}
