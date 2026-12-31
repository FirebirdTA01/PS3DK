/* libmstream internal names: every symbol the library defines for its own use
 * is renamed into the reserved __ps3dk_ms_ prefix, so it cannot collide with an
 * application's names (only the cellMS* API is public).  Included first by every
 * internal header. */
#ifndef MS_NAMES_H
#define MS_NAMES_H

#define ms_adpcm_batch             __ps3dk_ms_adpcm_batch
#define ms_adpcm_consume           __ps3dk_ms_adpcm_consume
#define ms_adpcm_decode            __ps3dk_ms_adpcm_decode
#define ms_adpcm_reset             __ps3dk_ms_adpcm_reset
#define ms_bus_paths               __ps3dk_ms_bus_paths
#define ms_stream_next_eq          __ps3dk_ms_stream_next_eq
#define ms_dsp_find                __ps3dk_ms_dsp_find
#define ms_dsp_init                __ps3dk_ms_dsp_init
#define ms_dsp_load                __ps3dk_ms_dsp_load
#define ms_dsp_reset               __ps3dk_ms_dsp_reset
#define ms_env_value               __ps3dk_ms_env_value
#define ms_event_push              __ps3dk_ms_event_push
#define ms_events_deliver          __ps3dk_ms_events_deliver
#define ms_fatal                   __ps3dk_ms_fatal
#define ms_frame_bytes             __ps3dk_ms_frame_bytes
#define ms_jobrec                  __ps3dk_ms_jobrec
#define ms_lock                    __ps3dk_ms_lock
#define ms_lock_end                __ps3dk_ms_lock_end
#define ms_lock_make               __ps3dk_ms_lock_make
#define ms_lock_when_free               __ps3dk_ms_lock_when_free
#define ms_mix_period              __ps3dk_ms_mix_period
#define ms_needed_size             __ps3dk_ms_needed_size
#define ms_adpcm_left              __ps3dk_ms_adpcm_left
#define ms_old_at                  __ps3dk_ms_old_at
#define ms_old_free                __ps3dk_ms_old_free
#define ms_old_give                __ps3dk_ms_old_give
#define ms_old_planned             __ps3dk_ms_old_planned
#define ms_old_take                __ps3dk_ms_old_take
#define ms_plan_period             __ps3dk_ms_plan_period
#define ms_port                    __ps3dk_ms_port
#define ms_port_period_blocks      __ps3dk_ms_port_period_blocks
#define ms_port_wait_free          __ps3dk_ms_port_wait_free
#define ms_priority_update         __ps3dk_ms_priority_update
#define ms_render_period           __ps3dk_ms_render_period
#define ms_route_get               __ps3dk_ms_route_get
#define ms_route_set               __ps3dk_ms_route_set
#define ms_sched_running           __ps3dk_ms_sched_running
#define ms_sched_stop              __ps3dk_ms_sched_stop
#define ms_sched_wake              __ps3dk_ms_sched_wake
#define ms_set_error               __ps3dk_ms_set_error
#define ms_signal_period           __ps3dk_ms_signal_period
#define ms_start                   __ps3dk_ms_start
#define ms_stop                    __ps3dk_ms_stop
#define ms_stream_close            __ps3dk_ms_stream_close
#define ms_stream_consume          __ps3dk_ms_stream_consume
#define ms_stream_counts           __ps3dk_ms_stream_counts
#define ms_stream_effective        __ps3dk_ms_stream_effective
#define ms_stream_finish           __ps3dk_ms_stream_finish
#define ms_stream_keep             __ps3dk_ms_stream_keep
#define ms_stream_restart          __ps3dk_ms_stream_restart
#define ms_stream_mixed            __ps3dk_ms_stream_mixed
#define ms_stream_open             __ps3dk_ms_stream_open
#define ms_stream_play             __ps3dk_ms_stream_play
#define ms_stream_route_reset      __ps3dk_ms_stream_route_reset
#define ms_stream_status           __ps3dk_ms_stream_status
#define ms_sys                     __ps3dk_ms_sys
#define ms_sys_live                __ps3dk_ms_sys_live
#define ms_system_init             __ps3dk_ms_system_init
#define ms_unlock                  __ps3dk_ms_unlock
/* the equaliser (ms_fft.c, ms_render.c) */
#define ms_eq_filter               __ps3dk_ms_eq_filter
#define ms_eq_tables               __ps3dk_ms_eq_tables
#define ms_eq_window               __ps3dk_ms_eq_window
#define ms_render_reset            __ps3dk_ms_render_reset
/* effects (ms_fx.h) */
#define ms_bus_paths_fx            __ps3dk_ms_bus_paths_fx
#define ms_fx_batch                __ps3dk_ms_fx_batch
#define ms_fx_begin                __ps3dk_ms_fx_begin
#define ms_fx_close                __ps3dk_ms_fx_close
#define ms_fx_current              __ps3dk_ms_fx_current
#define ms_fx_done                 __ps3dk_ms_fx_done
#define ms_fx_end                  __ps3dk_ms_fx_end
#define ms_fx_failed               __ps3dk_ms_fx_failed
#define ms_fx_room                 __ps3dk_ms_fx_room
#define ms_fx_stream               __ps3dk_ms_fx_stream
#define ms_fx_forward              __ps3dk_ms_fx_forward
#define ms_fx_get                  __ps3dk_ms_fx_get
#define ms_fx_inverse              __ps3dk_ms_fx_inverse
#define ms_fx_pages                __ps3dk_ms_fx_pages
#define ms_fx_put                  __ps3dk_ms_fx_put
#define ms_fx_put_params           __ps3dk_ms_fx_put_params
#define ms_fx_render               __ps3dk_ms_fx_render
#define ms_fx_setup                __ps3dk_ms_fx_setup
#define ms_fx_worker_spu_elf       __ps3dk_ms_fx_worker_spu_elf
#define ms_fx_worker_task_elf      __ps3dk_ms_fx_worker_task_elf
/* the embedded SPU worker images (defined in ms_worker_image.S / ms_worker_task_image.S) */
#define ms_worker_spu_elf          __ps3dk_ms_worker_spu_elf
#define ms_worker_task_elf         __ps3dk_ms_worker_task_elf

#endif
