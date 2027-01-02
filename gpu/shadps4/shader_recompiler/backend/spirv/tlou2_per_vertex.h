// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "common/types.h"

namespace Shader::Backend::SPIRV {
// An array of scalars has exactly one access-chain index. AMD's loaded
// scalar is the value itself, not a vector that can be CompositeExtract'ed.
template <typename Context,typename Param>
auto ReadPerVertexParam(Context& ctx,const Param& param,u32 comp,u32 vertex) {
    if (param.is_loaded) {
        if (param.num_components==1) return param.id_array[vertex];
        return ctx.OpCompositeExtract(param.component_type,param.id_array[vertex],comp);
    }
    if (param.num_components==1)
        return ctx.OpLoad(param.component_type,
                          ctx.OpAccessChain(param.pointer_type,param.id,ctx.ConstU32(vertex)));
    return ctx.OpLoad(param.component_type,
                      ctx.OpAccessChain(param.pointer_type,param.id,ctx.ConstU32(vertex),
                                        ctx.ConstU32(comp)));
}
} // namespace Shader::Backend::SPIRV
