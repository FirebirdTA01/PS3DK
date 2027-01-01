void RSX_FUNC(ResetCommandBuffer)(gcmContextData *context)
{
	u32 offset = 0x1000;			// init state offset;
#ifdef PS3TC_PROF_AUTO
	/* Return the report ring tail to the FIFO before checking room for the jump. */
	ps3dk_prof__auto_context_reset(context);
#endif
	RSX_CONTEXT_CURRENT_BEGIN(1);
	RSX_FUNC(SetJumpCommand)(context,offset);

	__sync();

	gcmControlRegister volatile *ctrl = gcmGetControlRegister();
	ctrl->put = offset;
	while(ctrl->get!=offset) usleep(30);

	/* The RSX now reads from the start of the default buffer; so must we.
	 * (The system resets the default FIFO context here as well.) */
	context->current = context->begin;
}

void RSX_FUNC(FlushBuffer)(gcmContextData *context)
{
	u32 offset = 0;
	gcmControlRegister volatile *ctrl = gcmGetControlRegister();

#ifdef PS3TC_PROF_AUTO
	/* may append a report-ring flush at current: before the barrier and PUT */
	ps3dk_prof__auto_preflush(context);
#endif
	__sync();
	gcmAddressToOffset(context->current,&offset);
#ifdef PS3TC_PROF_AUTO
	const uint32_t frontier = ps3dk_prof__auto_publish_before(context);
#endif
	ctrl->put = offset;
#ifdef PS3TC_PROF_AUTO
	__sync();
	ps3dk_prof__auto_publish_after(context,frontier);
	ps3dk_prof__fifo_account_native_publish(context,offset);
#endif
}

void RSX_FUNC(Finish)(gcmContextData *context,u32 ref_value)
{
#ifdef CELL_GCM_DEBUG
	/* Re-scan the buffer, then gCellGcmDebugCallback; a finish reached
	 * again from inside that callback returns at once (per-thread guard). */
	cellGcmDebugFinish(context);
#endif
	RSX_CONTEXT_CURRENT_BEGIN(2);
	RSX_FUNC(SetReferenceCommand)(context,ref_value);
	RSX_FUNC(FlushBuffer)(context);

	gcmControlRegister volatile *ctrl = gcmGetControlRegister();
	while(ctrl->ref!=ref_value) usleep(30);
}
