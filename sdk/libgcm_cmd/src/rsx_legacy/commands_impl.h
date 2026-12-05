void RSX_FUNC(SetReturnCommand)(gcmContextData *context)
{
	RSX_CONTEXT_CURRENT_BEGIN(1);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_FLAG_RETURN;
	RSX_CONTEXT_CURRENT_END(1);
}

void RSX_FUNC(SetCallCommand)(gcmContextData *context,u32 offset)
{
	RSX_CONTEXT_CURRENT_BEGIN(1);
	RSX_CONTEXT_CURRENTP[0] = (offset | RSX_METHOD_FLAG_CALL);
	RSX_CONTEXT_CURRENT_END(1);
}

void RSX_FUNC(SetJumpCommand)(gcmContextData *context,u32 offset)
{
	RSX_CONTEXT_CURRENT_BEGIN(1);
	RSX_CONTEXT_CURRENTP[0] = (offset | RSX_METHOD_FLAG_JUMP);
	RSX_CONTEXT_CURRENT_END(1);
}

void RSX_FUNC(SetNopCommand)(gcmContextData *context,u32 count)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_nop_command_unsafe(context, count);
#else
	ps3tc_gcm_state_nop_command(context, count);
#endif
}
 
void RSX_FUNC(SetSkipNop)(gcmContextData *context,u32 count)
{
	RSX_CONTEXT_CURRENT_BEGIN(1 + count);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_NOP, count);
	RSX_CONTEXT_CURRENT_END(1 + count);
}

void RSX_FUNC(SetClearColor)(gcmContextData *context,u32 color)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_clear_color_unsafe(context, color);
#else
	ps3tc_gcm_state_clear_color(context, color);
#endif
}

void RSX_FUNC(SetClearDepthStencil)(gcmContextData *context,u32 value)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_clear_depth_stencil_unsafe(context, value);
#else
	ps3tc_gcm_state_clear_depth_stencil(context, value);
#endif
}

void RSX_FUNC(SetReferenceCommand)(gcmContextData *context,u32 ref_value)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_reference_command_unsafe(context, ref_value);
#else
	ps3tc_gcm_state_reference_command(context, ref_value);
#endif
}

void RSX_FUNC(SetWriteBackendLabel)(gcmContextData *context,u8 index,u32 value)
{
#ifdef PS3TC_PROF_AUTO
	ps3dk_prof__auto_resource_write(context,2u,index);
#endif
	u32 offset = 0x10*index;
	u32 wvalue = (value&0xff00ff00) | ((value>>16)&0xff) | ((value&0xff)<<16);

	RSX_CONTEXT_CURRENT_BEGIN(4);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_SEMAPHORE_OFFSET,1);
	RSX_CONTEXT_CURRENTP[1] = offset;
	RSX_CONTEXT_CURRENTP[2] = RSX_METHOD(NV40TCL_SEMAPHORE_BACKENDWRITE_RELEASE,1);
	RSX_CONTEXT_CURRENTP[3] = wvalue;
	RSX_CONTEXT_CURRENT_END(4);
}

void RSX_FUNC(SetWriteTextureLabel)(gcmContextData *context,u8 index,u32 value)
{
#ifdef PS3TC_PROF_AUTO
	ps3dk_prof__auto_resource_write(context,2u,index);
#endif
	u32 offset = 0x10*index;

	RSX_CONTEXT_CURRENT_BEGIN(4);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_SEMAPHORE_OFFSET,1);
	RSX_CONTEXT_CURRENTP[1] = offset;
	RSX_CONTEXT_CURRENTP[2] = RSX_METHOD(NV40TCL_SEMAPHORE_TEXTUREREAD_RELEASE,1);
	RSX_CONTEXT_CURRENTP[3] = value;
	RSX_CONTEXT_CURRENT_END(4);
}

void RSX_FUNC(SetWaitLabel)(gcmContextData *context,u8 index,u32 value)
{
	u32 offset = 0x10*index;

	RSX_CONTEXT_CURRENT_BEGIN(4);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV406ETCL_SEMAPHORE_OFFSET,1);
	RSX_CONTEXT_CURRENTP[1] = offset;
	RSX_CONTEXT_CURRENTP[2] = RSX_METHOD(NV406ETCL_SEMAPHORE_ACQUIRE,1);
	RSX_CONTEXT_CURRENTP[3] = value;
	RSX_CONTEXT_CURRENT_END(4);
}

void RSX_FUNC(SetWriteCommandLabel)(gcmContextData *context,u8 index,u32 value)
{
#ifdef PS3TC_PROF_AUTO
	ps3dk_prof__auto_resource_write(context,2u,index);
#endif
	u32 offset = 0x10*index;

	RSX_CONTEXT_CURRENT_BEGIN(4);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV406ETCL_SEMAPHORE_OFFSET,1);
	RSX_CONTEXT_CURRENTP[1] = offset;
	RSX_CONTEXT_CURRENTP[2] = RSX_METHOD(NV406ETCL_SEMAPHORE_RELEASE,1);
	RSX_CONTEXT_CURRENTP[3] = value;
	RSX_CONTEXT_CURRENT_END(4);
}

void RSX_FUNC(SetSurface)(gcmContextData *context,const gcmSurface *surface)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_surface_unsafe(context, (const CellGcmSurface *)surface);
#else
	ps3tc_gcm_state_surface(context, (const CellGcmSurface *)surface);
#endif
}

/* Raster-state group: rsx* aliases over the shared natives in
 * <cell/gcm/gcm_state_native.h>.  Register names follow rsx/nv40.h;
 * the mapping is unchanged from the pre-patch rsx* bodies.
 * No clamping or argument translation — values written verbatim.
 * SAFE reserves via ps3tc_gcm_reserve; UNSAFE plain-writes. */
void RSX_FUNC(SetColorMask)(gcmContextData *context,u32 mask)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_color_mask_unsafe(context, mask);
#else
	ps3tc_gcm_state_color_mask(context, mask);
#endif
}

void RSX_FUNC(SetColorMaskMrt)(gcmContextData *context,u32 mask)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_color_mask_mrt_unsafe(context, mask);
#else
	ps3tc_gcm_state_color_mask_mrt(context, mask);
#endif
}

void RSX_FUNC(SetShadeModel)(gcmContextData *context,u32 shadeModel)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_shade_model_unsafe(context, shadeModel);
#else
	ps3tc_gcm_state_shade_model(context, shadeModel);
#endif
}

void RSX_FUNC(SetViewport)(gcmContextData *context,u16 x,u16 y,u16 width,u16 height,f32 min,f32 max,const f32 scale[4],const f32 offset[4])
{
#if RSX_UNSAFE
	ps3tc_gcm_state_viewport_unsafe(context, x, y, width, height, min, max, scale, offset);
#else
	ps3tc_gcm_state_viewport(context, x, y, width, height, min, max, scale, offset);
#endif
}

void RSX_FUNC(SetViewportClip)(gcmContextData *context,u8 sel,u16 width,u16 height)
{
	RSX_CONTEXT_CURRENT_BEGIN(3);

	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VIEWPORT_CLIP_HORIZ(sel),2);
	RSX_CONTEXT_CURRENTP[1] = ((width-1) << 16);
	RSX_CONTEXT_CURRENTP[2] = ((height-1) << 16);
	
	RSX_CONTEXT_CURRENT_END(3);
}

/* clip_plane family — NV40 native emitters in <cell/gcm/gcm_state_native.h>.
 * rsx* safe and rsx*-Unsafe both resolve to the native.  See
 * tests/sdk/gcm-state-native-test. */
void RSX_FUNC(SetUserClipPlaneControl)(gcmContextData *context,u32 plane0,u32 plane1,u32 plane2,u32 plane3,u32 plane4,u32 plane5)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_user_clip_plane_control_unsafe(context, plane0, plane1, plane2, plane3, plane4, plane5);
#else
	ps3tc_gcm_state_user_clip_plane_control(context, plane0, plane1, plane2, plane3, plane4, plane5);
#endif
}

/* Depth group: rsx* is a thin alias over the shared natives in
 * <cell/gcm/gcm_state_native.h>.  SAFE reserves via ps3tc_gcm_reserve;
 * UNSAFE plain-writes (same as pre-patch RSX_UNSAFE=1 body).
 * SetDepthWriteEnable backs cellGcmSetDepthMask. */
void RSX_FUNC(SetDepthTestEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_depth_test_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_depth_test_enable(context, enable);
#endif
}

void RSX_FUNC(SetDepthFunc)(gcmContextData *context,u32 func)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_depth_func_unsafe(context, func);
#else
	ps3tc_gcm_state_depth_func(context, func);
#endif
}

void RSX_FUNC(SetDepthWriteEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_depth_write_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_depth_write_enable(context, enable);
#endif
}

void RSX_FUNC(SetDepthFormat)(gcmContextData *context,u32 format)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);

	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_CONTROL0,1);
	RSX_CONTEXT_CURRENTP[1] = ((format&1)<<12) | 0x00100000;

	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(SetCullFaceEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_cull_face_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_cull_face_enable(context, enable);
#endif
}

void RSX_FUNC(SetCullFace)(gcmContextData *context,u32 cull)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_cull_face_unsafe(context, cull);
#else
	ps3tc_gcm_state_cull_face(context, cull);
#endif
}

void RSX_FUNC(SetFrontFace)(gcmContextData *context,u32 dir)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_front_face_unsafe(context, dir);
#else
	ps3tc_gcm_state_front_face(context, dir);
#endif
}

void RSX_FUNC(SetFrontPolygonMode)(gcmContextData *context,u32 mode)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_front_polygon_mode_unsafe(context, mode);
#else
	ps3tc_gcm_state_front_polygon_mode(context, mode);
#endif
}

void RSX_FUNC(SetBackPolygonMode)(gcmContextData *context,u32 mode)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_back_polygon_mode_unsafe(context, mode);
#else
	ps3tc_gcm_state_back_polygon_mode(context, mode);
#endif
}

void RSX_FUNC(SetPolygonOffsetFillEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_polygon_offset_fill_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_polygon_offset_fill_enable(context, enable);
#endif
}

void RSX_FUNC(SetPolygonOffset)(gcmContextData *context,f32 factor,f32 units)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_polygon_offset_unsafe(context, factor, units);
#else
	ps3tc_gcm_state_polygon_offset(context, factor, units);
#endif
}

void RSX_FUNC(SetPolygonOffsetLineEnable)(gcmContextData *context,u32 enable)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_POLYGON_OFFSET_LINE_ENABLE,1);
	RSX_CONTEXT_CURRENTP[1] = enable;
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(ClearSurface)(gcmContextData *context,u32 clear_mask)
{
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	const ps3tc_auto_call call = {3u,0u,0u,0u,0u,0u,0u,clear_mask};
	const uint32_t ticket = ps3dk_prof__auto_begin(context,&call,(uint64_t)(uintptr_t)__builtin_return_address(0));
#endif
	RSX_CONTEXT_CURRENT_BEGIN(6);

	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_CLEAR_BUFFERS,1);
	RSX_CONTEXT_CURRENTP[1] = clear_mask;
	RSX_CONTEXT_CURRENTP[2] = RSX_METHOD(NV40TCL_NOP,1);
	RSX_CONTEXT_CURRENTP[3] = 0;
	RSX_CONTEXT_CURRENTP[4] = RSX_METHOD(NV40TCL_WAIT_FOR_IDLE,1);
	RSX_CONTEXT_CURRENTP[5] = 0;

	RSX_CONTEXT_CURRENT_END(6);
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	ps3dk_prof__auto_end(context,ticket);
#endif
}

void RSX_FUNC(SetCylindricalWrap)(gcmContextData *context,u32 enable)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_CYLINDRICAL_WRAP,1);
	RSX_CONTEXT_CURRENTP[1] = enable;
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(SetTwoSideLightEnable)(gcmContextData *context,u32 enable)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_TWO_SIDE_LIGHT_EN,1);
	RSX_CONTEXT_CURRENTP[1] = enable;
	RSX_CONTEXT_CURRENT_END(2);
}

/* Stencil group: rsx* aliases over the shared natives in
 * <cell/gcm/gcm_state_native.h>.  Register names follow rsx/nv40.h; the
 * mapping is unchanged from the pre-patch rsx* bodies.
 * SAFE reserves via ps3tc_gcm_reserve (StencilFunc/Op reserve 4 words,
 * count=3 header); UNSAFE plain-writes. */
void RSX_FUNC(SetStencilFunc)(gcmContextData *context,u32 func,u32 ref,u32 mask)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_stencil_func_unsafe(context, func, ref, mask);
#else
	ps3tc_gcm_state_stencil_func(context, func, ref, mask);
#endif
}

void RSX_FUNC(SetStencilMask)(gcmContextData *context,u32 mask)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_stencil_mask_unsafe(context, mask);
#else
	ps3tc_gcm_state_stencil_mask(context, mask);
#endif
}

void RSX_FUNC(SetStencilOp)(gcmContextData *context,u32 fail,u32 depthFail,u32 depthPass)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_stencil_op_unsafe(context, fail, depthFail, depthPass);
#else
	ps3tc_gcm_state_stencil_op(context, fail, depthFail, depthPass);
#endif
}

void RSX_FUNC(SetStencilTestEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_stencil_test_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_stencil_test_enable(context, enable);
#endif
}

void RSX_FUNC(SetBackStencilFunc)(gcmContextData *context,u32 func,u32 ref,u32 mask)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_back_stencil_func_unsafe(context, func, ref, mask);
#else
	ps3tc_gcm_state_back_stencil_func(context, func, ref, mask);
#endif
}

void RSX_FUNC(SetBackStencilMask)(gcmContextData *context,u32 mask)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_back_stencil_mask_unsafe(context, mask);
#else
	ps3tc_gcm_state_back_stencil_mask(context, mask);
#endif
}

void RSX_FUNC(SetBackStencilOp)(gcmContextData *context,u32 fail,u32 depthFail,u32 depthPass)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_back_stencil_op_unsafe(context, fail, depthFail, depthPass);
#else
	ps3tc_gcm_state_back_stencil_op(context, fail, depthFail, depthPass);
#endif
}

void RSX_FUNC(SetTwoSidedStencilTestEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_two_sided_stencil_test_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_two_sided_stencil_test_enable(context, enable);
#endif
}

/* render_enable — branching native owned by the shared state-native header.
 * Two shapes inherited from the pre-patch body: GCM_CONDITIONAL emits a
 * 4-word packet with a leading NOP, other modes emit 2 words. */
void RSX_FUNC(SetRenderEnable)(gcmContextData *context,u8 mode,u32 index)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_render_enable_unsafe(context, mode, index);
#else
	ps3tc_gcm_state_render_enable(context, mode, index);
#endif
}

void RSX_FUNC(SetReport)(gcmContextData *context,u32 type,u32 index)
{
#ifdef PS3TC_PROF_AUTO
	ps3dk_prof__auto_resource_write(context,1u,index);
#endif
#if RSX_UNSAFE
	ps3tc_gcm_state_report_unsafe(context, type, index);
#else
	ps3tc_gcm_state_report(context, type, index);
#endif
}

void RSX_FUNC(SetClearReport)(gcmContextData *context,u32 type)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_clear_report_unsafe(context, type);
#else
	ps3tc_gcm_state_clear_report(context, type);
#endif
}

void RSX_FUNC(SetReportLocation)(gcmContextData *context,u32 location)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_report_location_unsafe(context, location);
#else
	ps3tc_gcm_state_report_location(context, location);
#endif
}

void RSX_FUNC(SetZPixelCountEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_zpass_pixel_count_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_zpass_pixel_count_enable(context, enable);
#endif
}

void RSX_FUNC(SetSCullControl)(gcmContextData *context,u8 sFunc,u8 sRef,u8 sMask)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_scull_control_unsafe(context, sFunc, sRef, sMask);
#else
	ps3tc_gcm_state_scull_control(context, sFunc, sRef, sMask);
#endif
}

void RSX_FUNC(SetZCullLimit)(gcmContextData *context,u16 moveforwardlimit,u16 pushbacklimit)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_zcull_limit_unsafe(context, moveforwardlimit, pushbacklimit);
#else
	ps3tc_gcm_state_zcull_limit(context, moveforwardlimit, pushbacklimit);
#endif
}

void RSX_FUNC(SetZCullStatsEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_zcull_stats_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_zcull_stats_enable(context, enable);
#endif
}

void RSX_FUNC(SetZCullControl)(gcmContextData *context,u8 zculldir,u8 zcullformat)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_zcull_control_unsafe(context, zculldir, zcullformat);
#else
	ps3tc_gcm_state_zcull_control(context, zculldir, zcullformat);
#endif
}

void RSX_FUNC(SetClearZCullSurface)(gcmContextData *context,u32 depth,u32 stencil)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_clear_zcull_surface_unsafe(context, depth, stencil);
#else
	ps3tc_gcm_state_clear_zcull_surface(context, depth, stencil);
#endif
}

void RSX_FUNC(SetZCullEnable)(gcmContextData *context,u32 depth,u32 stencil)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_zcull_enable_unsafe(context, depth, stencil);
#else
	ps3tc_gcm_state_zcull_enable(context, depth, stencil);
#endif
}

void RSX_FUNC(SetZCullInvalidate)(gcmContextData *context)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_invalidate_zcull_unsafe(context);
#else
	ps3tc_gcm_state_invalidate_zcull(context);
#endif
}

void RSX_FUNC(SetPolygonSmoothEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_polygon_smooth_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_polygon_smooth_enable(context, enable);
#endif
}

void RSX_FUNC(SetLineSmoothEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_line_smooth_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_line_smooth_enable(context, enable);
#endif
}

/* Dither enable: rsx* alias over the shared native. */
void RSX_FUNC(SetDitherEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_dither_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_dither_enable(context, enable);
#endif
}

void RSX_FUNC(LoadVertexProgramBlock)(gcmContextData *context,const rsxVertexProgram *program,const void *ucode)
{
	u32 pos = 0;
	const u32 *data = (const u32*)ucode;
	u32 startIndex = program->insn_start;
	u32 i,instCount = program->num_insn;

	/* One method packet per VP instruction (count=4).  The
	 * historical PSL1GHT shape was 8-instruction batches (count=32),
	 * which RPCS3 desyncs on for VPs with >= 16 instructions
	 * (= 2+ consecutive count=32 packets) — verified at
	 * samples/gcm/hello-ppu-cellgcm-vp-loop, fingerprint:
	 *   "RSX: FIFO error: possible desync event (last cmd =
	 *    0x1c0000d)" appearing once we cross the second loop iter.
	 * Real hardware accepts both shapes; the small-packet form is
	 * the empirically-safe option that every shipping sample also
	 * uses (rest branch, count <= 28). Per-instruction overhead is
	 * one extra header dword (5 dwords / insn vs 4 in batched form).
	 */
	RSX_CONTEXT_CURRENT_BEGIN(9 + instCount*5);

	RSX_CONTEXT_CURRENTP[pos++] = RSX_METHOD(NV40TCL_VP_UPLOAD_FROM_ID,2);
	RSX_CONTEXT_CURRENTP[pos++] = startIndex;
	RSX_CONTEXT_CURRENTP[pos++] = startIndex;

	for(i=0;i<instCount;i++) {
		RSX_CONTEXT_CURRENTP[pos]   = RSX_METHOD(NV40TCL_VP_UPLOAD_INST(0),4);
		RSX_CONTEXT_CURRENTP[pos+1] = data[0];
		RSX_CONTEXT_CURRENTP[pos+2] = data[1];
		RSX_CONTEXT_CURRENTP[pos+3] = data[2];
		RSX_CONTEXT_CURRENTP[pos+4] = data[3];
		pos  += 5;
		data += 4;
	}

	RSX_CONTEXT_CURRENTP[pos++] = RSX_METHOD(NV40TCL_VP_ATTRIB_EN,1);
	RSX_CONTEXT_CURRENTP[pos++] = program->input_mask;
	RSX_CONTEXT_CURRENTP[pos++] = RSX_METHOD(NV40TCL_VP_RESULT_EN,1);
	RSX_CONTEXT_CURRENTP[pos++] = (program->output_mask | GCM_ATTRIB_OUTPUT_MASK_POINTSIZE);

	RSX_CONTEXT_CURRENTP[pos++] = RSX_METHOD(NV40TCL_TRANSFORM_TIMEOUT,1);
	if(program->num_regs<=32)
		RSX_CONTEXT_CURRENTP[pos++] = 0x0020FFFF;
	else
		RSX_CONTEXT_CURRENTP[pos++] = 0x0030FFFF;

	RSX_CONTEXT_CURRENT_END(9 + instCount*5);
}

void RSX_FUNC(LoadFragmentProgramLocation)(gcmContextData *context,const rsxFragmentProgram *program,u32 offset,u32 location)
{
	u32 i;
	u32 texcoords,texcoord2D,texcoord3D;

	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_FP_ADDRESS,1);
	RSX_CONTEXT_CURRENTP[1] = ((location + 1) | (offset&0x1fffffff));
	RSX_CONTEXT_CURRENT_END(2);
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	if(__atomic_load_n(&ps3dk_prof__rsxf_active,__ATOMIC_RELAXED)) {
		/* RSX frame capture: the program bound at this offset (identity only; one load and a branch unless active) */
		void *ucode = NULL;
		u32 size = 0;
		rsxFragmentProgramGetUCode(program,&ucode,&size);
		ps3dk_prof__rsxf_fp_bind(context,ucode,size,offset);
	}
#endif

	texcoords = program->texcoords;
	texcoord2D = program->texcoord2D;
	texcoord3D = program->texcoord3D;
	for(i=0;i<8 && texcoords;i++) {
		if(texcoords&1) {
			RSX_CONTEXT_CURRENT_BEGIN(2);
			RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_TEX_COORD_CONTROL(i),1);
			RSX_CONTEXT_CURRENTP[1] = (((texcoord3D&1) << 4) | (texcoord2D&1));
			RSX_CONTEXT_CURRENT_END(2);
		}
		texcoords >>= 1;
		texcoord2D >>= 1;
		texcoord3D >>= 1;
	}

	{
		u32 num_regs = program->num_regs > 2 ? program->num_regs : 2;
		u32 fpcontrol = program->fp_control | (num_regs << NV40TCL_FP_CONTROL_TEMP_COUNT_SHIFT) | (1<<10);

		RSX_CONTEXT_CURRENT_BEGIN(2);
		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_FP_CONTROL,1);
		RSX_CONTEXT_CURRENTP[1] = fpcontrol;
		RSX_CONTEXT_CURRENT_END(2);
	}
}

void RSX_FUNC(UpdateFragmentProgramLocation)(gcmContextData *context,u32 offset,u32 location)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_update_fragment_program_location_unsafe(context, offset, location);
#else
	ps3tc_gcm_state_update_fragment_program_location(context, offset, location);
#endif
}

void RSX_FUNC(SetFragmentProgramControl)(gcmContextData *context,const rsxFragmentProgram *program,u8 allowTex,u8 reserved0,u8 reserved1)
{
	u32 num_regs = program->num_regs > 2 ? program->num_regs : 2;
	u32 fpcontrol = program->fp_control | ((allowTex<<15)&0x00008000) | (num_regs << NV40TCL_FP_CONTROL_TEMP_COUNT_SHIFT) | (1<<10);

	(void)reserved0;
	(void)reserved1;

	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_FP_CONTROL,1);
	RSX_CONTEXT_CURRENTP[1] = fpcontrol;
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(LoadVertexProgramParameterBlock)(gcmContextData *context,u32 base_const,u32 const_cnt,const f32 *value)
{
	u32 i, curr = 0;
	u32 block_cnt = ((const_cnt*4)>>5);
	u32 block_rem = ((const_cnt*4)&0x1f);
	u32 reserve = block_cnt*34 + (block_rem!=0 ? 2 + block_rem : 0);

	RSX_CONTEXT_CURRENT_BEGIN(reserve);

	for(i=0;i<block_cnt;i++) {
		u32 loadAt = base_const + i*8;

		RSX_CONTEXT_CURRENTP[curr+0] = RSX_METHOD(NV40TCL_VP_UPLOAD_CONST_ID,33);
		RSX_CONTEXT_CURRENTP[curr+1] = loadAt;

		RSX_MEMCPY(&RSX_CONTEXT_CURRENTP[curr+2],value,sizeof(f32)*16);
		RSX_MEMCPY(&RSX_CONTEXT_CURRENTP[curr+18],&value[16],sizeof(f32)*16);
		curr += 34;
		value += 32;
	}

	if (block_rem) {
		RSX_CONTEXT_CURRENTP[curr++] = RSX_METHOD(NV40TCL_VP_UPLOAD_CONST_ID,block_rem + 1);
		RSX_CONTEXT_CURRENTP[curr++] = base_const + block_cnt*8;

		block_rem >>= 2;
		for(i=0;i < block_rem;i++) {
			RSX_MEMCPY(&RSX_CONTEXT_CURRENTP[curr],value,sizeof(f32)*4);
			curr += 4;
			value += 4;
		}
	}

	RSX_CONTEXT_CURRENT_END(reserve);
}

void RSX_FUNC(LoadVertexProgram)(gcmContextData *context,const rsxVertexProgram *program,const void *ucode)
{
	u32 i;
	u32 base_const = program->const_start;
	rsxProgramConst *consts = rsxVertexProgramGetConsts(program);

	RSX_FUNC(LoadVertexProgramBlock)(context,program,ucode);

	for(i=0;i<program->num_const;i++) {
		if(consts[i].is_internal)
			RSX_FUNC(LoadVertexProgramParameterBlock)(context,consts[i].index + base_const,1,(f32*)consts[i].values);
	}
}

static inline __attribute__((always_inline)) void RSX_FUNC_INTERNAL(SetVertexProgramParameter)(gcmContextData *context,const rsxVertexProgram *program,const rsxProgramConst *param,const f32 *value)
{
	u32 base_const = program->const_start;
	f32 params[4] = {0.0f,0.0f,0.0f,0.0f};

	switch(param->type) {
		case PARAM_FLOAT3x4:
		case PARAM_FLOAT4x4:
			RSX_FUNC(LoadVertexProgramParameterBlock)(context,param->index + base_const,param->count,value);
			return;
		case PARAM_FLOAT3x3:
		case PARAM_FLOAT4x3:
		{
			u32 i;
			
			for(i=0;i<param->count;i++,value+=3) {
				params[0] = value[0];
				params[1] = value[1];
				params[2] = value[2];
				RSX_FUNC(LoadVertexProgramParameterBlock)(context,param->index + base_const + i,1,params);
			}
			return;
		}
		
		case PARAM_FLOAT4:
			RSX_FUNC(LoadVertexProgramParameterBlock)(context,param->index + base_const,1,value);
			return;
		case PARAM_FLOAT3:
			params[2] = value[2];
		case PARAM_FLOAT2:
			params[1] = value[1];
		case PARAM_FLOAT:
		case PARAM_FLOAT1:
			params[0] = value[0];
	}
	RSX_FUNC(LoadVertexProgramParameterBlock)(context,param->index + base_const,1,params);
}

void RSX_FUNC(SetVertexProgramParameter)(gcmContextData *context,const rsxVertexProgram *program,const rsxProgramConst *param,const f32 *value)
{
	RSX_FUNC_INTERNAL(SetVertexProgramParameter)(context, program, param, value);
}

void RSX_FUNC(SetVertexProgramConstants)(gcmContextData *context,u32 start,u32 count,const f32 *data)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_vertex_program_constants_unsafe(context, start, count, data);
#else
	ps3tc_gcm_state_vertex_program_constants(context, start, count, data);
#endif
}

void RSX_FUNC(SetVertexAttribOutputMask)(gcmContextData *context,u32 mask)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_vertex_attrib_output_mask_unsafe(context, mask);
#else
	ps3tc_gcm_state_vertex_attrib_output_mask(context, mask);
#endif
}

static inline __attribute__((always_inline)) void RSX_FUNC_INTERNAL(SetFragmentProgramParameter)(gcmContextData *context,const rsxFragmentProgram *program,const rsxProgramConst *param,const f32 *value,u32 offset,u32 location)
{
	s32 i;
	f32 params[4] = {0.0f,0.0f,0.0f,0.0f};

	switch(param->type) {
		case PARAM_FLOAT:
		case PARAM_FLOAT1:
		case PARAM_BOOL:
		case PARAM_BOOL1:
		{
			if(param->index!=0xffffffff) {
				rsxConstOffsetTable *co_table = rsxFragmentProgramGetConstOffsetTable(program,param->index);

				params[0] = swapF32_16(value[0]);

				for(i=0;i<co_table->num;i++)
					RSX_FUNC(InlineTransfer)(context,offset + co_table->offset[i],params,1,location);
			}
			return;
		}

		case PARAM_FLOAT2:
		case PARAM_BOOL2:
		{
			if(param->index!=0xffffffff) {
				rsxConstOffsetTable *co_table = rsxFragmentProgramGetConstOffsetTable(program,param->index);

				params[0] = swapF32_16(value[0]);
				params[1] = swapF32_16(value[1]);

				for(i=0;i<co_table->num;i++)
					RSX_FUNC(InlineTransfer)(context,offset + co_table->offset[i],params,2,location);
			}
			return;
		}

		case PARAM_FLOAT3:
		case PARAM_BOOL3:
		{
			if(param->index!=0xffffffff) {
				rsxConstOffsetTable *co_table = rsxFragmentProgramGetConstOffsetTable(program,param->index);

				params[0] = swapF32_16(value[0]);
				params[1] = swapF32_16(value[1]);
				params[2] = swapF32_16(value[2]);

				for(i=0;i<co_table->num;i++)
					RSX_FUNC(InlineTransfer)(context,offset + co_table->offset[i],params,3,location);
			}
			return;
		}

		case PARAM_FLOAT4:
		case PARAM_BOOL4:
		{
			if(param->index!=0xffffffff) {
				rsxConstOffsetTable *co_table = rsxFragmentProgramGetConstOffsetTable(program,param->index);

				params[0] = swapF32_16(value[0]);
				params[1] = swapF32_16(value[1]);
				params[2] = swapF32_16(value[2]);
				params[3] = swapF32_16(value[3]);

				for(i=0;i<co_table->num;i++)
					RSX_FUNC(InlineTransfer)(context,offset + co_table->offset[i],params,4,location);
			}
			return;
		}

		case PARAM_FLOAT3x3:
		case PARAM_FLOAT4x3:
		{
			s32 j,cnt = param->count;
			for(j=0;j<cnt;j++,value+=3) {
				if(param[j].index!=0xffffffff) {
					rsxConstOffsetTable *co_table = rsxFragmentProgramGetConstOffsetTable(program,param[j].index);

					params[0] = swapF32_16(value[0]);
					params[1] = swapF32_16(value[1]);
					params[2] = swapF32_16(value[2]);

					for(i=0;i<co_table->num;i++)
						RSX_FUNC(InlineTransfer)(context,offset + co_table->offset[i],params,3,location);
				}
			}
			return;
		}

		case PARAM_FLOAT3x4:
		case PARAM_FLOAT4x4:
		{
			s32 j,cnt = param->count;
			for(j=0;j<cnt;j++,value+=4) {
				if(param[j].index!=0xffffffff) {
					rsxConstOffsetTable *co_table = rsxFragmentProgramGetConstOffsetTable(program,param[j].index);

					params[0] = swapF32_16(value[0]);
					params[1] = swapF32_16(value[1]);
					params[2] = swapF32_16(value[2]);
					params[3] = swapF32_16(value[3]);

					for(i=0;i<co_table->num;i++)
						RSX_FUNC(InlineTransfer)(context,offset + co_table->offset[i],params,4,location);
				}
			}
			return;
		}
	}
}

void RSX_FUNC(SetFragmentProgramParameter)(gcmContextData *context,const rsxFragmentProgram *program,const rsxProgramConst *param,const f32 *value,u32 offset,u32 location)
{
	RSX_FUNC_INTERNAL(SetFragmentProgramParameter)(context, program, param, value, offset, location);
}

void RSX_FUNC(SetFragmentProgramGammaEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_fragment_program_gamma_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_fragment_program_gamma_enable(context, enable);
#endif
}

void RSX_FUNC(DrawVertexBegin)(gcmContextData *context,u32 type)
{
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	/* RSX frame capture: an immediate draw opens here and ends at DrawVertexEnd (one load and a branch otherwise) */
	if(__atomic_load_n(&ps3dk_prof__rsxf_active,__ATOMIC_RELAXED)) {
		const ps3tc_auto_call prof_call = {9u,type,0u,0u,0u,0u,0u,0u};
		(void)ps3dk_prof__auto_begin(context,&prof_call,(uint64_t)(uintptr_t)__builtin_return_address(0));
	}
#endif
	/* Like every other draw: invalidate the vertex file (three zero words,
	 * non-incrementing), then BEGIN_END(type). */
	RSX_CONTEXT_CURRENT_BEGIN(6);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VTX_CACHE_INVALIDATE,3);
	RSX_CONTEXT_CURRENTP[1] = 0;
	RSX_CONTEXT_CURRENTP[2] = 0;
	RSX_CONTEXT_CURRENTP[3] = 0;
	RSX_CONTEXT_CURRENTP[4] = RSX_METHOD(NV40TCL_BEGIN_END,1);
	RSX_CONTEXT_CURRENTP[5] = type;
	RSX_CONTEXT_CURRENT_END(6);
}

void RSX_FUNC(DrawVertexEnd)(gcmContextData *context)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_BEGIN_END,1);
	RSX_CONTEXT_CURRENTP[1] = NV40TCL_BEGIN_END_STOP;
	RSX_CONTEXT_CURRENT_END(2);
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	if(__atomic_load_n(&ps3dk_prof__rsxf_active,__ATOMIC_RELAXED))
		ps3dk_prof__auto_end_open(context);
#endif
}

void RSX_FUNC(DrawVertex1f)(gcmContextData *context,u8 idx,f32 v)
{
	ieee32 d;
	d.f = v;

	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VTX_ATTR_1F_X(idx),1);
	RSX_CONTEXT_CURRENTP[1] = d.u;
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(DrawVertex2f)(gcmContextData *context,u8 idx,const f32 v[2])
{
	RSX_CONTEXT_CURRENT_BEGIN(3);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VTX_ATTR_2F_X(idx),2);
	RSX_MEMCPY(&RSX_CONTEXT_CURRENTP[1],v,sizeof(f32)*2);
	RSX_CONTEXT_CURRENT_END(3);
}

void RSX_FUNC(DrawVertex3f)(gcmContextData *context,u8 idx,const f32 v[3])
{
	RSX_CONTEXT_CURRENT_BEGIN(4);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VTX_ATTR_3F_X(idx),3);
	RSX_MEMCPY(&RSX_CONTEXT_CURRENTP[1],v,sizeof(f32)*3);
	RSX_CONTEXT_CURRENT_END(4);
}

void RSX_FUNC(DrawVertex4f)(gcmContextData *context,u8 idx,const f32 v[4])
{
#if RSX_UNSAFE
	ps3tc_gcm_state_vertex_data_4f_unsafe(context, idx, v);
#else
	ps3tc_gcm_state_vertex_data_4f(context, idx, v);
#endif
}

void RSX_FUNC(DrawVertex4s)(gcmContextData *context,u8 idx,const s16 v[4])
{
	RSX_CONTEXT_CURRENT_BEGIN(3);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VTX_ATTR_4I_0(idx),2);
	/* Each s16 goes into its own half-word: widen through u16 so a negative
	 * low component cannot sign-extend over the high one. */
	RSX_CONTEXT_CURRENTP[1] = ((u32)(u16)v[0] | ((u32)(u16)v[1]<<16));
	RSX_CONTEXT_CURRENTP[2] = ((u32)(u16)v[2] | ((u32)(u16)v[3]<<16));
	RSX_CONTEXT_CURRENT_END(3);
}

void RSX_FUNC(DrawVertexScaled4s)(gcmContextData *context,u8 idx,const s16 v[4])
{
	RSX_CONTEXT_CURRENT_BEGIN(3);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VTX_ATTR_4I_SCALED_0(idx),2);
	/* Each s16 goes into its own half-word: widen through u16 so a negative
	 * low component cannot sign-extend over the high one. */
	RSX_CONTEXT_CURRENTP[1] = ((u32)(u16)v[0] | ((u32)(u16)v[1]<<16));
	RSX_CONTEXT_CURRENTP[2] = ((u32)(u16)v[2] | ((u32)(u16)v[3]<<16));
	RSX_CONTEXT_CURRENT_END(3);
}

void RSX_FUNC(DrawVertex2s)(gcmContextData *context,u8 idx,const s16 v[2])
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VTX_ATTR_2I(idx),1);
	/* Widen through u16: a negative v[0] must not overwrite v[1]. */
	RSX_CONTEXT_CURRENTP[1] = ((u32)(u16)v[0] | ((u32)(u16)v[1]<<16));
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(DrawVertex4ub)(gcmContextData *context,u8 idx,const u8 v[4])
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VTX_ATTR_4UB(idx),1);
	/* Unsigned shifts: v[3] << 24 on a promoted int is a signed overflow. */
	RSX_CONTEXT_CURRENTP[1] = ((u32)v[0] | ((u32)v[1]<<8) | ((u32)v[2]<<16) | ((u32)v[3]<<24));
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(SetFrequencyDividerOperation)(gcmContextData *context,u16 operation)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_frequency_divider_operation_unsafe(context, operation);
#else
	ps3tc_gcm_state_frequency_divider_operation(context, operation);
#endif
}

void RSX_FUNC(InvalidateVertexCache)(gcmContextData *context)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_invalidate_vertex_cache_unsafe(context);
#else
	ps3tc_gcm_state_invalidate_vertex_cache(context);
#endif
}

void RSX_FUNC(InvalidateTextureCache)(gcmContextData *context,u32 type)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_invalidate_texture_cache_unsafe(context, type);
#else
	ps3tc_gcm_state_invalidate_texture_cache(context, type);
#endif
}

void RSX_FUNC(LoadTexture)(gcmContextData *context,u8 index,const gcmTexture *texture)
{
	u32 format,offset,swizzle,size0,size1;

	RSX_CONTEXT_CURRENT_BEGIN(9);

	offset = texture->offset;
	format = ((texture->location + 1) | (texture->cubemap << 2) | 
			  (texture->dimension << NV40TCL_TEX_FORMAT_DIMS_SHIFT) |
			  (texture->format << NV40TCL_TEX_FORMAT_FORMAT_SHIFT) |
			  (texture->mipmap << NV40TCL_TEX_FORMAT_MIPMAP_COUNT_SHIFT) |
			  NV40TCL_TEX_FORMAT_NO_BORDER | 0x8000);
	swizzle = texture->remap;
	size0 = (texture->width << NV40TCL_TEX_SIZE0_W_SHIFT) | texture->height;
	size1 = (texture->depth << NV40TCL_TEX_SIZE1_DEPTH_SHIFT) | texture->pitch;

	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_TEX_OFFSET(index),2);		// set offset and format for texture at once
	RSX_CONTEXT_CURRENTP[1] = offset;
	RSX_CONTEXT_CURRENTP[2] = format;

	RSX_CONTEXT_CURRENTP[3] = RSX_METHOD(NV40TCL_TEX_SWIZZLE(index),1);		// set remap order or swizzle respectively for texture
	RSX_CONTEXT_CURRENTP[4] = swizzle;

	RSX_CONTEXT_CURRENTP[5] = RSX_METHOD(NV40TCL_TEX_SIZE0(index),1);		// set width and height for texture
	RSX_CONTEXT_CURRENTP[6] = size0;

	RSX_CONTEXT_CURRENTP[7] = RSX_METHOD(NV40TCL_TEX_SIZE1(index),1);		// set pitch and depth for texture
	RSX_CONTEXT_CURRENTP[8] = size1;

#ifdef CELL_GCM_DEBUG
	/* Advance first, so a check callback that writes commands into this
	 * context writes after the texture words, never over them; then the
	 * description check (which marks the packet) and the packet check. */
	{
		/* One saved start for both hooks: the texture check's callback may
		 * append words or relocate current before the packet check runs. */
		const u32 *tex_start = context->current;
		context->current += 9;
		PS3TC_GCM_DEBUG_TEXTURE(tex_start, texture, 1);
		PS3TC_GCM_DEBUG_PACKET(tex_start, 9);
	}
#else
	RSX_CONTEXT_CURRENT_END(9);
#endif
}

void RSX_FUNC(LoadVertexTexture)(gcmContextData *context,u8 index,const gcmTexture *texture)
{
	u32 format,offset,control,imagerect;
		
	offset = texture->offset;
	format = (texture->location + 1) | (texture->dimension << 4) |
			 (texture->format << 8) | (texture->mipmap << 16);
	imagerect = texture->height | (texture->width << 16);
	control   = texture->pitch;

	RSX_CONTEXT_CURRENT_BEGIN(7);

	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VP_TEXTURE_OFFSET(index),2);	// set offset and format for texture at once
	RSX_CONTEXT_CURRENTP[1] = offset;
	RSX_CONTEXT_CURRENTP[2] = format;
	
	RSX_CONTEXT_CURRENTP[3] = RSX_METHOD(NV40TCL_VP_TEXTURE_CONTROL3(index),1);	// set pitch for texture
	RSX_CONTEXT_CURRENTP[4] = control;
	
	RSX_CONTEXT_CURRENTP[5] = RSX_METHOD(NV40TCL_VP_TEXTURE_IMAGE_RECT(index),1);	// set width and height for texture
	RSX_CONTEXT_CURRENTP[6] = imagerect;
	
	RSX_CONTEXT_CURRENT_END(7);
}

void RSX_FUNC(TextureControl)(gcmContextData *context,u8 index,u32 enable,u16 minlod,u16 maxlod,u8 maxaniso)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_TEX_ENABLE(index),1);
	RSX_CONTEXT_CURRENTP[1] = ((enable << NV40TCL_TEX_ENABLE_SHIFT) | (minlod << NV40TCL_TEX_MINLOD_SHIFT) | (maxlod << NV40TCL_TEX_MAXLOD_SHIFT) | (maxaniso << NV40TCL_TEX_MAXANISO_SHIFT));
	RSX_CONTEXT_CURRENT_END(2);
}

/* A thin alias over the shared native in <cell/gcm/gcm_tex_bridge.h>. */
void RSX_FUNC(VertexTextureControl)(gcmContextData *context,u8 index,u32 enable,u16 minlod,u16 maxlod)
{
#if RSX_UNSAFE
	ps3tc_gcm_vertex_texture_control_unsafe(context, index, enable, minlod, maxlod);
#else
	ps3tc_gcm_vertex_texture_control(context, index, enable, minlod, maxlod);
#endif
}

void RSX_FUNC(TextureFilter)(gcmContextData *context,u8 index,u16 bias,u8 min,u8 mag,u8 conv)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_TEX_FILTER(index),1);
	RSX_CONTEXT_CURRENTP[1] = ((mag << NV40TCL_TEX_FILTER_MAG_SHIFT) | (min << NV40TCL_TEX_FILTER_MIN_SHIFT) | (conv << NV40TCL_TEX_FILTER_CONV_SHIFT) | (bias&0x1fff));
	RSX_CONTEXT_CURRENT_END(2);
}

/* A thin alias over the shared native in <cell/gcm/gcm_tex_bridge.h>. */
void RSX_FUNC(VertexTextureFilter)(gcmContextData *context,u8 index,u16 bias)
{
#if RSX_UNSAFE
	ps3tc_gcm_vertex_texture_filter_unsafe(context, index, bias);
#else
	ps3tc_gcm_vertex_texture_filter(context, index, bias);
#endif
}

void RSX_FUNC(TextureWrapMode)(gcmContextData *context,u8 index,u8 wraps,u8 wrapt,u8 wrapr,u8 unsignedRemap,u8 zfunc,u8 gamma)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_TEX_WRAP(index),1);
	RSX_CONTEXT_CURRENTP[1] = ((wraps << NV40TCL_TEX_WRAP_S_SHIFT) |
							   (wrapt << NV40TCL_TEX_WRAP_T_SHIFT) |
							   (wrapr << NV40TCL_TEX_WRAP_R_SHIFT) |
							   (unsignedRemap << NV40TCL_TEX_UREMAP_SHIFT) |
							   (gamma << NV40TCL_TEX_GAMMA_SHIFT) |
							   (zfunc << NV40TCL_TEX_ZFUNC_SHIFT));
	RSX_CONTEXT_CURRENT_END(2);
}

/* A thin alias over the shared native in <cell/gcm/gcm_tex_bridge.h>. */
void RSX_FUNC(VertexTextureWrapMode)(gcmContextData *context,u8 index,u8 wraps,u8 wrapt)
{
#if RSX_UNSAFE
	ps3tc_gcm_vertex_texture_address_unsafe(context, index, wraps, wrapt);
#else
	ps3tc_gcm_vertex_texture_address(context, index, wraps, wrapt);
#endif
}

void RSX_FUNC(TextureBorderColor)(gcmContextData *context,u8 index,u32 color)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_texture_border_color_unsafe(context, index, color);
#else
	ps3tc_gcm_state_texture_border_color(context, index, color);
#endif
}

/* A thin alias over the shared native in <cell/gcm/gcm_tex_bridge.h>. */
void RSX_FUNC(VertexTextureBorderColor)(gcmContextData *context,u8 index,u32 color)
{
#if RSX_UNSAFE
	ps3tc_gcm_vertex_texture_border_color_unsafe(context, index, color);
#else
	ps3tc_gcm_vertex_texture_border_color(context, index, color);
#endif
}

void RSX_FUNC(TextureOptimization)(gcmContextData *context,u8 index,u8 slope,u8 iso,u8 aniso)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_TEX_CONTROL2(index),1);
	RSX_CONTEXT_CURRENTP[1] = ((0x2d<<8) | (aniso<<7) | (iso<<6) | slope);
	RSX_CONTEXT_CURRENT_END(2);
}

/* A thin alias over the shared native in <cell/gcm/gcm_state_native.h>,
 * which owns the TEX_ANISO_SPREAD word packing (also behind
 * cellGcmSetAnisoSpread). */
void RSX_FUNC(TextureAnisoSpread)(gcmContextData *context,u8 index,u8 reduceSamplesEnable,u8 hReduceSamplesEnable,u8 vReduceSamplesEnable,u8 spacingSelect,u8 hSpacingSelect,u8 vSpacingSelect)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_aniso_spread_unsafe(context, index, reduceSamplesEnable, hReduceSamplesEnable, vReduceSamplesEnable, spacingSelect, hSpacingSelect, vSpacingSelect);
#else
	ps3tc_gcm_state_aniso_spread(context, index, reduceSamplesEnable, hReduceSamplesEnable, vReduceSamplesEnable, spacingSelect, hSpacingSelect, vSpacingSelect);
#endif
}

void RSX_FUNC(SetZMinMaxControl)(gcmContextData *context,u8 cullNearFar,u8 zClampEnable,u8 cullIgnoreW)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_zminmax_control_unsafe(context, cullNearFar, zClampEnable, cullIgnoreW);
#else
	ps3tc_gcm_state_zminmax_control(context, cullNearFar, zClampEnable, cullIgnoreW);
#endif
}

void RSX_FUNC(SetDepthBoundsTestEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_depth_bounds_test_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_depth_bounds_test_enable(context, enable);
#endif
}

void RSX_FUNC(SetDepthBounds)(gcmContextData *context,f32 zMin,f32 zMax)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_depth_bounds_unsafe(context, zMin, zMax);
#else
	ps3tc_gcm_state_depth_bounds(context, zMin, zMax);
#endif
}

void RSX_FUNC(BindVertexArrayAttrib)(gcmContextData *context,u8 attr,u16 frequency,u32 offset,u8 stride,u8 elems,u8 dtype,u8 location)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_vertex_data_array_unsafe(context, attr, frequency, stride, elems, dtype, location, offset);
#else
	ps3tc_gcm_state_vertex_data_array(context, attr, frequency, stride, elems, dtype, location, offset);
#endif
}

static inline __attribute__((always_inline)) void RSX_FUNC_INTERNAL(DrawVertexArray)(gcmContextData *context,u32 type,u32 start,u32 count)
{
	u32 i,j,lcount,loop,rest;

	/* A zero-vertex draw emits nothing: --count below would wrap to
	 * 0xffffffff and write about 8000 batches of 2047 words. */
	if(!count) return;
	
	--count;
	lcount = count&0xff;
	count >>= 8;
	
	loop = count/RSX_MAX_METHOD_COUNT;
	rest = count%RSX_MAX_METHOD_COUNT;
	
	RSX_CONTEXT_CURRENT_BEGIN(8);

	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VTX_CACHE_INVALIDATE,3);
	RSX_CONTEXT_CURRENTP[1] = 0;
	RSX_CONTEXT_CURRENTP[2] = 0;
	RSX_CONTEXT_CURRENTP[3] = 0;
	
	RSX_CONTEXT_CURRENTP[4] = RSX_METHOD(NV40TCL_BEGIN_END,1);
	RSX_CONTEXT_CURRENTP[5] = type;

	RSX_CONTEXT_CURRENTP[6] = RSX_METHOD(NV40TCL_VB_VERTEX_BATCH,1);
	RSX_CONTEXT_CURRENTP[7] = ((lcount<<24) | start);
	
	RSX_CONTEXT_CURRENT_END(8);
	
	start += (lcount + 1);
	for(i=0;i < loop;i++) {
		RSX_CONTEXT_CURRENT_BEGIN(1 + RSX_MAX_METHOD_COUNT);
		
		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VB_VERTEX_BATCH, RSX_MAX_METHOD_COUNT);
		RSX_CONTEXT_CURRENTP++;
		
		for(j=0;j<RSX_MAX_METHOD_COUNT;j++) {
			RSX_CONTEXT_CURRENTP[0] = (0xff000000 | start);
			RSX_CONTEXT_CURRENTP++;
			start += 0x100;
		}
		
		PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + RSX_MAX_METHOD_COUNT), (1 + RSX_MAX_METHOD_COUNT));
	}	

	if(rest) {
		RSX_CONTEXT_CURRENT_BEGIN(1 + rest);

		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VB_VERTEX_BATCH, rest);
		RSX_CONTEXT_CURRENTP++;
		
		for(j=0;j < rest;j++) {
			RSX_CONTEXT_CURRENTP[0] = (0xff000000 | start);
			RSX_CONTEXT_CURRENTP++;
			start += 0x100;
		}
		PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + rest), (1 + rest));
	}
		
	RSX_CONTEXT_CURRENT_BEGIN(2);
	
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_BEGIN_END, 1);
	RSX_CONTEXT_CURRENTP[1] = NV40TCL_BEGIN_END_STOP;

	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(DrawVertexArray)(gcmContextData *context,u32 type,u32 start,u32 count)
{
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	const ps3tc_auto_call call = {1u,type,start,count,0u,0u,0u,0u};
	const uint32_t ticket = ps3dk_prof__auto_begin(context,&call,(uint64_t)(uintptr_t)__builtin_return_address(0));
#endif
	RSX_FUNC_INTERNAL(DrawVertexArray)(context,type,start,count);
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	ps3dk_prof__auto_end(context,ticket);
#endif
}

void RSX_FUNC(DrawInlineVertexArray)(gcmContextData *context,u8 type,u32 count,const void *data)
{
	u32 i,j,loop,rest;
	u32 *value = (u32*)data;
	
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	/* RSX frame capture: timed as its own draw kind (one load and a branch unless the capture is active) */
	const int prof_on = __atomic_load_n(&ps3dk_prof__rsxf_active,__ATOMIC_RELAXED) != (void *)0;
	const ps3tc_auto_call prof_call = {7u,type,0u,count,0u,0u,0u,0u};
	const uint32_t prof_ticket = prof_on ? ps3dk_prof__auto_begin(context,&prof_call,(uint64_t)(uintptr_t)__builtin_return_address(0)) : 0u;
#endif
	loop = count/RSX_MAX_METHOD_COUNT;
	rest = count%RSX_MAX_METHOD_COUNT;
	
	RSX_CONTEXT_CURRENT_BEGIN(6);
	
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VTX_CACHE_INVALIDATE,3);
	RSX_CONTEXT_CURRENTP[1] = 0;
	RSX_CONTEXT_CURRENTP[2] = 0;
	RSX_CONTEXT_CURRENTP[3] = 0;

	RSX_CONTEXT_CURRENTP[4] = RSX_METHOD(NV40TCL_BEGIN_END,1);
	RSX_CONTEXT_CURRENTP[5] = type;
	
	RSX_CONTEXT_CURRENT_END(6);

	for(i=0;i < loop;i++) {
		RSX_CONTEXT_CURRENT_BEGIN(1 + RSX_MAX_METHOD_COUNT);

		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VERTEX_DATA, RSX_MAX_METHOD_COUNT);
		RSX_CONTEXT_CURRENTP++;
		
		for(j=0;j < RSX_MAX_METHOD_COUNT;j++) {
			RSX_CONTEXT_CURRENTP[0] = *value;
			RSX_CONTEXT_CURRENTP++;
			value++;
		}
		PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + RSX_MAX_METHOD_COUNT), (1 + RSX_MAX_METHOD_COUNT));
	}
	
	if(rest) {
		RSX_CONTEXT_CURRENT_BEGIN(1 + rest);

		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VERTEX_DATA, rest);
		RSX_CONTEXT_CURRENTP++;
		
		for(j=0;j < rest;j++) {
			RSX_CONTEXT_CURRENTP[0] = *value;
			RSX_CONTEXT_CURRENTP++;
			value++;
		}
		PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + rest), (1 + rest));
	}

	RSX_CONTEXT_CURRENT_BEGIN(2);
	
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_BEGIN_END,1);
	RSX_CONTEXT_CURRENTP[1] = NV40TCL_BEGIN_END_STOP;

	RSX_CONTEXT_CURRENT_END(2);
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	if(prof_on) ps3dk_prof__auto_end(context,prof_ticket);
#endif
}

static inline __attribute__((always_inline)) void RSX_FUNC_INTERNAL(DrawIndexArray)(gcmContextData *context,u8 type,u32 offset,u32 count,u8 data_type,u8 location)
{
	u32 i,start,mcount;
	u32 misalignedcount,odd;

	/* A zero-index draw emits nothing (no empty BEGIN/END pair). */
	if(!count) return;

	if(data_type == GCM_INDEX_TYPE_32B)
		misalignedcount = (((offset + 127)&~127) - offset)>>2;
	else
		misalignedcount = (((offset + 127)&~127) - offset)>>1;

	odd = (misalignedcount && misalignedcount < count) ? 1 : 0;
	
	RSX_CONTEXT_CURRENT_BEGIN(7 + odd*2);

	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VTX_CACHE_INVALIDATE, 1);
	RSX_CONTEXT_CURRENTP[1] = 0;

	RSX_CONTEXT_CURRENTP[2] = RSX_METHOD(NV40TCL_VB_INDEX_BATCH_OFFSET, 2);
	RSX_CONTEXT_CURRENTP[3] = offset;
	RSX_CONTEXT_CURRENTP[4] = (((data_type) << 4) | location);

	RSX_CONTEXT_CURRENTP[5] = RSX_METHOD(NV40TCL_BEGIN_END, 1);
	RSX_CONTEXT_CURRENTP[6] = type;
	
	start = 0;
	if(odd) {
		u32 tmp = misalignedcount - 1;
		
		RSX_CONTEXT_CURRENTP[7] = RSX_METHOD(NV40TCL_VB_INDEX_BATCH_DRAW, 1);
		RSX_CONTEXT_CURRENTP[8] = ((tmp<<24) | start);

		start += misalignedcount;
		count -= misalignedcount;
	}
	
	RSX_CONTEXT_CURRENT_END(7 + odd*2);

	while(count > 0x7ff00) {
		RSX_CONTEXT_CURRENT_BEGIN(1 + RSX_MAX_METHOD_COUNT);
		
		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VB_INDEX_BATCH_DRAW, RSX_MAX_METHOD_COUNT);
		RSX_CONTEXT_CURRENTP++;
		
		for(i=0;i < RSX_MAX_METHOD_COUNT;i++) {
			RSX_CONTEXT_CURRENTP[0] = (0xff000000 | start);
			RSX_CONTEXT_CURRENTP++;
			start += 0x100;
		}

		count -= 0x7ff00;
		PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + RSX_MAX_METHOD_COUNT), (1 + RSX_MAX_METHOD_COUNT));
	}
	
	mcount = (count + 0xff)>>8;
	
	RSX_CONTEXT_CURRENT_BEGIN(1 + mcount);
	
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VB_INDEX_BATCH_DRAW, mcount);
	RSX_CONTEXT_CURRENTP++;
	
	while(count > 0x100) {
		RSX_CONTEXT_CURRENTP[0] = (0xff000000 | start);
		RSX_CONTEXT_CURRENTP++;
		start += 0x100;
		count -= 0x100;
	}
	
	if(count) {
		--count;	
		RSX_CONTEXT_CURRENTP[0] = ((count<<24) | start);
		RSX_CONTEXT_CURRENTP++;
	}	

	PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + mcount), (1 + mcount));
	RSX_CONTEXT_CURRENT_BEGIN(2);
	
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_BEGIN_END, 1);
	RSX_CONTEXT_CURRENTP[1] = NV40TCL_BEGIN_END_STOP;
 	
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(DrawIndexArray)(gcmContextData *context,u8 type,u32 offset,u32 count,u8 data_type,u8 location)
{
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	const ps3tc_auto_call call = {2u,type,0u,count,offset,data_type,location,0u};
	const uint32_t ticket = ps3dk_prof__auto_begin(context,&call,(uint64_t)(uintptr_t)__builtin_return_address(0));
#endif
	RSX_FUNC_INTERNAL(DrawIndexArray)(context,type,offset,count,data_type,location);
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	ps3dk_prof__auto_end(context,ticket);
#endif
}

void RSX_FUNC(DrawInlineIndexArray16)(gcmContextData *context,u8 type,u32 start,u32 count,const u16 *data)
{
	u32 odd,lcount;
	u32 loop,rest,i,j;
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	/* RSX frame capture: timed as its own draw kind (one load and a branch unless the capture is active) */
	const int prof_on = __atomic_load_n(&ps3dk_prof__rsxf_active,__ATOMIC_RELAXED) != (void *)0;
	const ps3tc_auto_call prof_call = {8u,type,start,count,0u,1u,0u,0u};
	const uint32_t prof_ticket = prof_on ? ps3dk_prof__auto_begin(context,&prof_call,(uint64_t)(uintptr_t)__builtin_return_address(0)) : 0u;
#endif
	
	if(count&1) {
		odd = 1;
		lcount = count - 1;
	} else {
		odd = 0;
		lcount = count;
	}
	
	data = data + start;
	loop = (lcount>>1)/RSX_MAX_METHOD_COUNT;
	rest = (lcount>>1)%RSX_MAX_METHOD_COUNT;
	
	RSX_CONTEXT_CURRENT_BEGIN(6 + odd*2);
	
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VTX_CACHE_INVALIDATE, 3);
	RSX_CONTEXT_CURRENTP[1] = 0;
	RSX_CONTEXT_CURRENTP[2] = 0;
	RSX_CONTEXT_CURRENTP[3] = 0;
	
	RSX_CONTEXT_CURRENTP[4] = RSX_METHOD(NV40TCL_BEGIN_END, 1);
	RSX_CONTEXT_CURRENTP[5] = type;
	
	if(odd) {
		RSX_CONTEXT_CURRENTP[6] = RSX_METHOD_NI(NV40TCL_VB_ELEMENT_U32, 1);
		RSX_CONTEXT_CURRENTP[7] = data[0];
		data++;
	}
	
	RSX_CONTEXT_CURRENT_END(6 + odd*2);
	
	for(i=0;i < loop;i++) {
		RSX_CONTEXT_CURRENT_BEGIN(1 + RSX_MAX_METHOD_COUNT);

		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VB_ELEMENT_U16, RSX_MAX_METHOD_COUNT);
		RSX_CONTEXT_CURRENTP++;

		for(j=0;j < RSX_MAX_METHOD_COUNT;j++) {
			RSX_CONTEXT_CURRENTP[0] = (data[0] | (data[1]<<16));
			RSX_CONTEXT_CURRENTP++;
			data += 2;
		}
		PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + RSX_MAX_METHOD_COUNT), (1 + RSX_MAX_METHOD_COUNT));
	}
	
	if(rest) {
		RSX_CONTEXT_CURRENT_BEGIN(1 + rest);
	
		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VB_ELEMENT_U16, rest);
		RSX_CONTEXT_CURRENTP++;
		
		for(j=0;j < rest;j++) {
			RSX_CONTEXT_CURRENTP[0] = (data[0] | (data[1]<<16));
			RSX_CONTEXT_CURRENTP++;
			data += 2;
		}
		PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + rest), (1 + rest));
	}
	
	RSX_CONTEXT_CURRENT_BEGIN(2);
	
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_BEGIN_END, 1);
	RSX_CONTEXT_CURRENTP[1] = NV40TCL_BEGIN_END_STOP;
	
	RSX_CONTEXT_CURRENT_END(2);
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	if(prof_on) ps3dk_prof__auto_end(context,prof_ticket);
#endif
}

void RSX_FUNC(DrawInlineIndexArray32)(gcmContextData *context,u8 type,u32 start,u32 count,const u32 *data)
{
	u32 i,j;
	u32 loop,rest;
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	/* RSX frame capture: timed as its own draw kind (one load and a branch unless the capture is active) */
	const int prof_on = __atomic_load_n(&ps3dk_prof__rsxf_active,__ATOMIC_RELAXED) != (void *)0;
	const ps3tc_auto_call prof_call = {8u,type,start,count,0u,0u,0u,0u};
	const uint32_t prof_ticket = prof_on ? ps3dk_prof__auto_begin(context,&prof_call,(uint64_t)(uintptr_t)__builtin_return_address(0)) : 0u;
#endif
	
	data = data + start;
	loop = count/RSX_MAX_METHOD_COUNT;
	rest = count%RSX_MAX_METHOD_COUNT;
	
	RSX_CONTEXT_CURRENT_BEGIN(6);
	
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VTX_CACHE_INVALIDATE, 3);
	RSX_CONTEXT_CURRENTP[1] = 0;
	RSX_CONTEXT_CURRENTP[2] = 0;
	RSX_CONTEXT_CURRENTP[3] = 0;
	
	RSX_CONTEXT_CURRENTP[4] = RSX_METHOD(NV40TCL_BEGIN_END, 1);
	RSX_CONTEXT_CURRENTP[5] = type;
	
	RSX_CONTEXT_CURRENT_END(6);
	
	for(i=0;i < loop;i++) {
		RSX_CONTEXT_CURRENT_BEGIN(1 + RSX_MAX_METHOD_COUNT);
		
		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VB_ELEMENT_U32, RSX_MAX_METHOD_COUNT);
		RSX_CONTEXT_CURRENTP++;
		
		for(j=0;j < RSX_MAX_METHOD_COUNT;j++) {
			RSX_CONTEXT_CURRENTP[0] = *data;
			RSX_CONTEXT_CURRENTP++;
			data++;
		}
		PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + RSX_MAX_METHOD_COUNT), (1 + RSX_MAX_METHOD_COUNT));
	}
	
	if(rest) {
		RSX_CONTEXT_CURRENT_BEGIN(1 + rest);
		
		RSX_CONTEXT_CURRENTP[0] = RSX_METHOD_NI(NV40TCL_VB_ELEMENT_U32, rest);
		RSX_CONTEXT_CURRENTP++;
		
		for(j=0;j < rest;j++) {
			RSX_CONTEXT_CURRENTP[0] = *data;
			RSX_CONTEXT_CURRENTP++;
			data++;
		}
		PS3TC_GCM_DEBUG_PACKET(RSX_CONTEXT_CURRENTP - (1 + rest), (1 + rest));
	}

	RSX_CONTEXT_CURRENT_BEGIN(2);
	
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_BEGIN_END, 1);
	RSX_CONTEXT_CURRENTP[1] = NV40TCL_BEGIN_END_STOP;

	RSX_CONTEXT_CURRENT_END(2);
#if defined(PS3TC_PROF_AUTO) && !RSX_UNSAFE
	if(prof_on) ps3dk_prof__auto_end(context,prof_ticket);
#endif
}

void RSX_FUNC(SetRestartIndexEnable)(gcmContextData *context,u32 enable)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_RESTART_INDEX_ENABLE,1);
	RSX_CONTEXT_CURRENTP[1] = enable;
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(SetRestartIndex)(gcmContextData *context,u32 index)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_RESTART_INDEX,1);
	RSX_CONTEXT_CURRENTP[1] = index;
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(SetScissor)(gcmContextData *context,u16 x,u16 y,u16 w,u16 h)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_scissor_unsafe(context, x, y, w, h);
#else
	ps3tc_gcm_state_scissor(context, x, y, w, h);
#endif
}

void RSX_FUNC(SetAntialiasingControl)(gcmContextData *context,u32 enable,u32 alphaToCoverage,u32 alphaToOne,u32 sampleMask)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_anti_aliasing_control_unsafe(context, enable, alphaToCoverage, alphaToOne, sampleMask);
#else
	ps3tc_gcm_state_anti_aliasing_control(context, enable, alphaToCoverage, alphaToOne, sampleMask);
#endif
}

void RSX_FUNC(InlineTransfer)(gcmContextData *context,u32 dstOffset,const void *srcAddress,u32 sizeInWords,u8 location)
{
	u32 *src;
	u32 pixelShift;
	u32 cnt,pos = 0;
	u32 padSizeInWords;
	u32 alignedVideoOffset;

	alignedVideoOffset = dstOffset&~0x3f;
	pixelShift = (dstOffset&0x3f)>>2;

	padSizeInWords = (sizeInWords + 1)&~0x01;

	RSX_CONTEXT_CURRENT_BEGIN(12 + padSizeInWords);

	/* The 2D-surface destination DMA context is shared state on
	 * subchannel 3: rsxSetTransferImage / rsxSetTransferScaleMode
	 * rebind it to the HOST buffer for any *_TO_MAIN blit, and the
	 * bind persists.  It must be re-established per transfer, or an
	 * inline transfer that follows a local-to-main readback lands in
	 * host memory at this offset instead of in RSX-local memory
	 * (observed: FP embedded-constant patches silently not applied
	 * after the first readback blit).  Do not hoist this to init. */
	RSX_CONTEXT_CURRENTP[pos++] = RSX_SUBCHANNEL_METHOD(3,NV04_CONTEXT_SURFACES_2D_DMA_IMAGE_DESTIN,1);
	RSX_CONTEXT_CURRENTP[pos++] = GCM_DMA_MEMORY_FRAME_BUFFER + location;

	RSX_CONTEXT_CURRENTP[pos++] = RSX_SUBCHANNEL_METHOD(3,NV04_CONTEXT_SURFACES_2D_OFFSET_DESTIN,1);
	RSX_CONTEXT_CURRENTP[pos++] = alignedVideoOffset;

	RSX_CONTEXT_CURRENTP[pos++] = RSX_SUBCHANNEL_METHOD(3,NV04_CONTEXT_SURFACES_2D_FORMAT,2);
	RSX_CONTEXT_CURRENTP[pos++] = NV04_CONTEXT_SURFACES_2D_FORMAT_Y32;
	RSX_CONTEXT_CURRENTP[pos++] = ((0x1000 << 16) | 0x1000);

	RSX_CONTEXT_CURRENTP[pos++] = RSX_SUBCHANNEL_METHOD(5,NV01_IMAGE_FROM_CPU_POINT,3);
	RSX_CONTEXT_CURRENTP[pos++] = ((0 << 16) | pixelShift);
	RSX_CONTEXT_CURRENTP[pos++] = ((1 << 16) | sizeInWords);
	RSX_CONTEXT_CURRENTP[pos++] = ((1 << 16) | sizeInWords);

	RSX_CONTEXT_CURRENTP[pos++] = RSX_SUBCHANNEL_METHOD(5,NV01_IMAGE_FROM_CPU_COLOR(0),padSizeInWords);

	cnt = 0;
	src = (u32*)srcAddress;
	while(cnt<sizeInWords) {
		RSX_CONTEXT_CURRENTP[pos++] = src[cnt];
		cnt++;
	}
	if(padSizeInWords!=sizeInWords)
		RSX_CONTEXT_CURRENTP[pos++] = 0;

	RSX_CONTEXT_CURRENT_END(12 + padSizeInWords);
}

void RSX_FUNC(SetAlphaFunc)(gcmContextData *context,u32 alphaFunc,u32 ref)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_alpha_func_unsafe(context, alphaFunc, ref);
#else
	ps3tc_gcm_state_alpha_func(context, alphaFunc, ref);
#endif
}

void RSX_FUNC(SetAlphaTestEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_alpha_test_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_alpha_test_enable(context, enable);
#endif
}

/* Blend / dither group: rsx* aliases over the shared natives in
 * <cell/gcm/gcm_state_native.h>.  SAFE reserves via ps3tc_gcm_reserve;
 * UNSAFE plain-writes.  BlendFunc = 3 words; BlendEquation = 2;
 * BlendColor = 4 (two method packets). */
void RSX_FUNC(SetBlendFunc)(gcmContextData *context,u16 sfcolor,u16 dfcolor,u16 sfalpha,u16 dfalpha)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_blend_func_unsafe(context, sfcolor, dfcolor, sfalpha, dfalpha);
#else
	ps3tc_gcm_state_blend_func(context, sfcolor, dfcolor, sfalpha, dfalpha);
#endif
}

void RSX_FUNC(SetBlendEquation)(gcmContextData *context,u16 color,u16 alpha)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_blend_equation_unsafe(context, color, alpha);
#else
	ps3tc_gcm_state_blend_equation(context, color, alpha);
#endif
}

void RSX_FUNC(SetBlendColor)(gcmContextData *context,u32 color0,u32 color1)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_blend_color_unsafe(context, color0, color1);
#else
	ps3tc_gcm_state_blend_color(context, color0, color1);
#endif
}

void RSX_FUNC(SetBlendEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_blend_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_blend_enable(context, enable);
#endif
}

void RSX_FUNC(SetBlendOptimization)(gcmContextData *context,u32 enable)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_DST_COL_REDUCE,1);
	RSX_CONTEXT_CURRENTP[1] = enable;
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(SetBlendEnableMrt)(gcmContextData *context, u32 mrt1, u32 mrt2, u32 mrt3)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_BLEND_ENABLE_MRT,1);
	RSX_CONTEXT_CURRENTP[1] = ((mrt3<<3) | (mrt2<<2) | (mrt1<<1));
	RSX_CONTEXT_CURRENT_END(2);
}

/* Logic-OP pair: rsx* is a thin alias over the shared natives in
 * <cell/gcm/gcm_state_native.h>.  SAFE reserves via ps3tc_gcm_reserve;
 * UNSAFE writes plainly (no buffer check) — same as pre-patch. */
void RSX_FUNC(SetLogicOp)(gcmContextData *context,u32 op)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_logic_op_unsafe(context, op);
#else
	ps3tc_gcm_state_logic_op(context, op);
#endif
}

void RSX_FUNC(SetLogicOpEnable)(gcmContextData *context,u32 enable)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_logic_op_enable_unsafe(context, enable);
#else
	ps3tc_gcm_state_logic_op_enable(context, enable);
#endif
}

void RSX_FUNC(SetFogMode)(gcmContextData *context,u32 mode)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_fog_mode_unsafe(context, mode);
#else
	ps3tc_gcm_state_fog_mode(context, mode);
#endif
}

void RSX_FUNC(SetFogParams)(gcmContextData *context,f32 p0,f32 p1)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_fog_params_unsafe(context, p0, p1);
#else
	ps3tc_gcm_state_fog_params(context, p0, p1);
#endif
}

void RSX_FUNC(SetTransformBranchBits)(gcmContextData *context,u32 branchBits)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);

	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_VP_TRANSFORM_BRANCH_BITS,1);
	RSX_CONTEXT_CURRENTP[1] = branchBits;

	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(SetPointSpriteControl)(gcmContextData *context,u32 enable,u32 rmode,u32 texcoordMask)
{
	RSX_CONTEXT_CURRENT_BEGIN(4);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_POINT_PARAMS_ENABLE,1);
	RSX_CONTEXT_CURRENTP[1] = enable;
	RSX_CONTEXT_CURRENTP[2] = RSX_METHOD(NV40TCL_POINT_SPRITE_CONTROL,1);
	RSX_CONTEXT_CURRENTP[3] = (texcoordMask | (rmode<<1) | enable);
	RSX_CONTEXT_CURRENT_END(4);
}

void RSX_FUNC(SetPointSize)(gcmContextData *context,f32 size)
{
	ieee32 d;
	
	d.f = size;
	
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_POINT_SIZE,1);
	RSX_CONTEXT_CURRENTP[1] = d.u;
	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(SetTransferData)(gcmContextData *context,u8 mode,u32 dst,u32 outpitch,u32 src,u32 inpitch,u32 linelength,u32 linecount)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_transfer_data_unsafe(context, mode, dst, (s32)outpitch, src, (s32)inpitch, linelength, linecount);
#else
	ps3tc_gcm_state_transfer_data(context, mode, dst, (s32)outpitch, src, (s32)inpitch, linelength, linecount);
#endif
}

void RSX_FUNC(SetTransferDataMode)(gcmContextData *context,u8 mode)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_transfer_data_mode_unsafe(context, mode);
#else
	ps3tc_gcm_state_transfer_data_mode(context, mode);
#endif
}

void RSX_FUNC(SetTransferDataOffset)(gcmContextData *context,u32 dst,u32 src)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_transfer_data_offset_unsafe(context, dst, src);
#else
	ps3tc_gcm_state_transfer_data_offset(context, dst, src);
#endif
}

void RSX_FUNC(SetTransferDataFormat)(gcmContextData *context,s32 inpitch,s32 outpitch,u32 linelength,u32 linecount,u8 inbytes,u8 outbytes)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_transfer_data_format_unsafe(context, inpitch, outpitch, linelength, linecount, inbytes, outbytes);
#else
	ps3tc_gcm_state_transfer_data_format(context, inpitch, outpitch, linelength, linecount, inbytes, outbytes);
#endif
}

void RSX_FUNC(SetTransferImage)(gcmContextData *context,u8 mode,u32 dstOffset,u32 dstPitch,u32 dstX,u32 dstY,u32 srcOffset,u32 srcPitch,u32 srcX,u32 srcY,u32 width,u32 height,u32 bytesPerPixel)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_transfer_image_unsafe(context, mode, dstOffset, dstPitch, dstX, dstY, srcOffset, srcPitch, srcX, srcY, width, height, bytesPerPixel);
#else
	ps3tc_gcm_state_transfer_image(context, mode, dstOffset, dstPitch, dstX, dstY, srcOffset, srcPitch, srcX, srcY, width, height, bytesPerPixel);
#endif
}

void RSX_FUNC(SetTransferScaleMode)(gcmContextData *context,u8 mode,u8 surface)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_transfer_scale_mode_unsafe(context, mode, surface);
#else
	ps3tc_gcm_state_transfer_scale_mode(context, mode, surface);
#endif
}

void RSX_FUNC(SetTransferScaleSurface)(gcmContextData *context,const gcmTransferScale *scale,const gcmTransferSurface *surface)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_transfer_scale_surface_unsafe(context, scale, surface);
#else
	ps3tc_gcm_state_transfer_scale_surface(context, scale, surface);
#endif
}

void RSX_FUNC(SetTransferScaleSwizzle)(gcmContextData *context,const gcmTransferScale *scale,const gcmTransferSwizzle *swizzle)
{
#if RSX_UNSAFE
	ps3tc_gcm_state_transfer_scale_swizzle_unsafe(context, scale, swizzle);
#else
	ps3tc_gcm_state_transfer_scale_swizzle(context, scale, swizzle);
#endif
}

static inline __attribute__((always_inline)) void RSX_FUNC_INTERNAL(SetConvertSwizzleFormat)(gcmContextData *context,u32 dstOffset,u32 dstWidth,u32 dstHeight,u32 dstX,u32 dstY,u32 srcOffset,u32 srcPitch,u32 srcX,u32 srcY,u32 width,u32 height,u32 bytesPerPixel,u32 mode)
{
    const u32 NV_MEM2MEM_MAX_HEIGHT_VALUE = 2047;
    const u32 NV_SURFACE_SWIZZLED_MAX_DIM = 10;
	u32 dstwlog2 = 31 - __cntlzw(dstWidth);
	u32 dsthlog2 = 31 - __cntlzw(dstHeight);
	
	switch(bytesPerPixel) {
        case 2:
        case 4:
            break;
        case 8:
            dstWidth <<= 1;
            dstX <<= 1;
            srcX <<= 1;
            width <<= 1;
            bytesPerPixel >>= 1;
            dstwlog2 += 1;
            break;
        case 16:
            dstWidth <<= 2;
            dstX <<= 2;
            srcX <<= 2;
            width <<= 2;
            bytesPerPixel >>= 2;
            dstwlog2 += 2;
            break;
        default:
        	return;
	}
	
    if((dstwlog2 <= 1) || (dsthlog2 == 0)) {
        u32 dstPitch;
        u32 linesLeft;

		dstPitch = bytesPerPixel<<dstwlog2;
		srcOffset = srcOffset + srcX*bytesPerPixel + srcY*srcPitch;
		dstOffset = dstOffset + dstX*bytesPerPixel + dstY*dstPitch;

        for(linesLeft=height;linesLeft;) {
            u32 actualHeight = (linesLeft > NV_MEM2MEM_MAX_HEIGHT_VALUE) ?  NV_MEM2MEM_MAX_HEIGHT_VALUE :  linesLeft;

			// todo: this is incorrect for the vid->vid case
			rsxSetTransferData(context,mode,dstOffset,dstPitch,srcOffset,srcPitch,width*bytesPerPixel,actualHeight);

            srcOffset = srcOffset + actualHeight*srcPitch;
            dstOffset = dstOffset + actualHeight*dstPitch;
            linesLeft -= actualHeight;
        }
        return;
	} else {
		u32 yTop,xEnd,yEnd,x,y;
        u32 srcFormat,dstFormat,logWidthLimit,logHeightLimit;
		u32 srcHandle = (mode&0x01) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
		u32 dstHandle = (mode&0x02) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;

		RSX_CONTEXT_CURRENT_BEGIN(6);
		RSX_CONTEXT_CURRENTP[0] = RSX_SUBCHANNEL_METHOD(4,NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN,1);
		RSX_CONTEXT_CURRENTP[1] = dstHandle;
		RSX_CONTEXT_CURRENTP[2] = RSX_SUBCHANNEL_METHOD(6,NV03_SCALED_IMAGE_FROM_MEMORY_DMA_IMAGE,1);
		RSX_CONTEXT_CURRENTP[3] = srcHandle;
		RSX_CONTEXT_CURRENTP[4] = RSX_SUBCHANNEL_METHOD(6,NV01_IMAGE_FROM_CPU_SURFACE,1);
		RSX_CONTEXT_CURRENTP[5] = GCM_CONTEXT_SWIZZLE2D;		
		RSX_CONTEXT_CURRENT_END(6);

		switch(bytesPerPixel)
		{
		case 2:
			srcFormat = GCM_TRANSFER_SCALE_FORMAT_R5G6B5;
			dstFormat = GCM_TRANSFER_SURFACE_FORMAT_R5G6B5;
			break;
		case 4:
			srcFormat = GCM_TRANSFER_SCALE_FORMAT_A8R8G8B8;
			dstFormat = GCM_TRANSFER_SURFACE_FORMAT_A8R8G8B8;
			break;
		case 1:
		default:
			return;
		}

        logWidthLimit  = (dstwlog2 > NV_SURFACE_SWIZZLED_MAX_DIM) ? NV_SURFACE_SWIZZLED_MAX_DIM : dstwlog2;
        logHeightLimit = (dsthlog2 > NV_SURFACE_SWIZZLED_MAX_DIM) ? NV_SURFACE_SWIZZLED_MAX_DIM : dsthlog2;

        srcOffset += (srcX - dstX)*bytesPerPixel + (srcY - dstY)*srcPitch;

        xEnd = dstX + width;
        yEnd = dstY + height;

        yTop = dstY&~((1<< NV_SURFACE_SWIZZLED_MAX_DIM) - 1);
        for(y=dstY;y < yEnd;) {
            u32 xLeft;
            u32 yBottom;
            u32 bltHeight;

            yBottom = yTop + (1<<NV_SURFACE_SWIZZLED_MAX_DIM);
            if(yBottom > (1ul << dsthlog2)) {
                yBottom = (1<<dsthlog2);
            }
            bltHeight = (yBottom > yEnd) ? yEnd - y : yBottom - y;

            xLeft = dstX&~((1<<NV_SURFACE_SWIZZLED_MAX_DIM) - 1);
            for(x=dstX; x < xEnd;) {
                u32 xRight;
                u32 bltWidth;
                u32 blockSrcOffset;
                u32 blockDstOffset;
                u32 blockX;
                u32 blockY;
                u32 srcWidth;

                xRight = xLeft + (1<<NV_SURFACE_SWIZZLED_MAX_DIM);
                bltWidth = (xRight > xEnd ) ? xEnd - x : xRight - x;

				if(!dstwlog2)
					blockDstOffset = dstOffset + yTop*bytesPerPixel;
				else if(!dsthlog2)
					blockDstOffset = dstOffset + xLeft*bytesPerPixel;
				else {
					u32 log = (dstwlog2 < dsthlog2) ? dstwlog2 : dsthlog2;  
					u32 doubleLog = log<<1;                     
					u32 upperMask = ~((1<<doubleLog) - 1);      
					u32 lowerMask = ~upperMask;                   

					uint32_t upperU = (xLeft<<log)&upperMask;
					uint32_t upperV = (yTop << log)&upperMask;
					uint32_t lower  = ((xLeft&0x001)<<0) | ((yTop&0x001)<<1) | 
									  ((xLeft&0x002)<<1) | ((yTop&0x002)<<2) |
									  ((xLeft&0x004)<<2) | ((yTop&0x004)<<3) |
									  ((xLeft&0x008)<<3) | ((yTop&0x008)<<4) |
									  ((xLeft&0x010)<<4) | ((yTop&0x010)<<5) |
									  ((xLeft&0x020)<<5) | ((yTop&0x020)<<6) |
									  ((xLeft&0x040)<<6) | ((yTop&0x040)<<7) |
									  ((xLeft&0x080)<<7) | ((yTop&0x080)<<8) |
									  ((xLeft&0x100)<<8) | ((yTop&0x100)<<9) |
									  ((xLeft&0x200)<<9) | ((yTop&0x200)<<10) |
									  ((xLeft&0x400)<<10) | ((yTop&0x400)<<11) |
									  ((xLeft&0x800)<<11) | ((yTop&0x800)<<12);

					blockDstOffset = dstOffset + ((lower&lowerMask) | upperU | upperV)*bytesPerPixel;
				}
				
                blockX = x&((1<<NV_SURFACE_SWIZZLED_MAX_DIM) - 1);
                blockY = y&((1<<NV_SURFACE_SWIZZLED_MAX_DIM) - 1);

                blockSrcOffset = srcOffset + x*bytesPerPixel + y*srcPitch;

                srcWidth = (bltWidth < 16) ? 16 : (bltWidth + 1)&~1;

				RSX_CONTEXT_CURRENT_BEGIN(18);
				
				RSX_CONTEXT_CURRENTP[0] = RSX_SUBCHANNEL_METHOD(4,NV04_SWIZZLED_SURFACE_FORMAT,2);
				RSX_CONTEXT_CURRENTP[1] = ((logHeightLimit<<24) | (logWidthLimit<<16) |(dstFormat));
				RSX_CONTEXT_CURRENTP[2] = blockDstOffset;
				
				RSX_CONTEXT_CURRENTP[3] = RSX_SUBCHANNEL_METHOD(6,NV04_SCALED_IMAGE_FROM_MEMORY_COLOR_CONVERSION,9);
				RSX_CONTEXT_CURRENTP[4] = GCM_TRANSFER_CONVERSION_TRUNCATE;
				RSX_CONTEXT_CURRENTP[5] = srcFormat;
				RSX_CONTEXT_CURRENTP[6] = GCM_TRANSFER_OPERATION_SRCCOPY;
				RSX_CONTEXT_CURRENTP[7] = ((blockY<<16) | blockX);
				RSX_CONTEXT_CURRENTP[8] = ((bltHeight<<16) | bltWidth);
				RSX_CONTEXT_CURRENTP[9] = ((blockY<<16) | blockX);
				RSX_CONTEXT_CURRENTP[10] = ((bltHeight<<16) | bltWidth);
				RSX_CONTEXT_CURRENTP[11] = 0x00100000;
				RSX_CONTEXT_CURRENTP[12] = 0x00100000;
				
				RSX_CONTEXT_CURRENTP[13] = RSX_SUBCHANNEL_METHOD(6,NV04_SCALED_IMAGE_FROM_MEMORY_SIZE,4);
				RSX_CONTEXT_CURRENTP[14] = ((bltHeight<<16) | srcWidth);
				RSX_CONTEXT_CURRENTP[15] = ((GCM_TRANSFER_INTERPOLATOR_NEAREST<<24) | (GCM_TRANSFER_ORIGIN_CORNER<<16) | srcPitch);
				RSX_CONTEXT_CURRENTP[16] = blockSrcOffset;
				RSX_CONTEXT_CURRENTP[17] = 0;
				
				RSX_CONTEXT_CURRENT_END(18);
				
                x = xLeft = xRight;
            }
            y = yTop = yBottom;
        }
	}
}

void RSX_FUNC(SetConvertSwizzleFormat)(gcmContextData *context,u32 dstOffset,u32 dstWidth,u32 dstHeight,u32 dstX,u32 dstY,u32 srcOffset,u32 srcPitch,u32 srcX,u32 srcY,u32 width,u32 height,u32 bytesPerPixel,u32 mode)
{
	RSX_FUNC_INTERNAL(SetConvertSwizzleFormat)(context,dstOffset,dstWidth,dstHeight,dstX,dstY,srcOffset,srcPitch,srcX,srcY,width,height,bytesPerPixel,mode);
}

void RSX_FUNC(SetTimeStamp)(gcmContextData *context,u32 index)
{
#ifdef PS3TC_PROF_AUTO
	ps3dk_prof__auto_resource_write(context,1u,index);
#endif
	RSX_CONTEXT_CURRENT_BEGIN(2);

	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_QUERY_GET,1);
	RSX_CONTEXT_CURRENTP[1] = (((index << 4)&0x0fffffff) | 0x10000000);

	RSX_CONTEXT_CURRENT_END(2);
}

void RSX_FUNC(SetWaitForIdle)(gcmContextData *context)
{
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_CONTEXT_CURRENTP[0] = RSX_METHOD(NV40TCL_WAIT_FOR_IDLE, 1);
	RSX_CONTEXT_CURRENTP[1] = 0;
	RSX_CONTEXT_CURRENT_END(2);
}
