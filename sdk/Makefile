# sdk/Makefile
#
# Top-level SDK build/install.  From here you can build every piece
# of our SDK with a single `make install`:
#
#   - header-only portions (sys/*, sysutil/*, cell/pad.h, etc.)
#     lay down into $(PS3DEV)/psl1ght/ppu/include/ directly.
#   - libgcm_cmd/ ships its own Makefile and is invoked recursively.
#
# This is the user-facing entry point - no separate bridging scripts.
# When we cut PSL1GHT loose, the install prefix migrates to our own
# tree but the contract here stays the same.

PS3DEV      ?= $(error PS3DEV is not set - run: source scripts/env.sh)
PS3DK       ?= $(PS3DEV)/ps3dk
INSTALL_INC     := $(PS3DK)/ppu/include
INSTALL_INC_SPU := $(PS3DK)/spu/include
INSTALL_LIB      := $(PS3DK)/ppu/lib
INSTALL_LIB_LP64 := $(INSTALL_LIB)/lp64
INSTALL_MANIFEST := $(PS3DK)/.ps3dk-install-manifest

# Path to the version generator (relative to this Makefile).
VERSION_SH  := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../scripts/version.sh)
TOOLCHAIN_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)

HEADERS := \
    include/ps3dk/prof.h \
    include/ps3dk/prof_func.h \
    include/ps3dk/prof_counter.h \
    include/ps3dk/prof_wait.h \
    include/ps3dk/prof_fifo.h \
    include/ps3dk/prof_auto.h \
    include/ps3dk/prof_rolling.h \
    include/ps3dk/prof_wait_internal.h \
    include/ppu-types.h \
    include/ppu-asm.h \
    include/ppu-lv2.h \
    include/stdarg.h \
    include/stdio.h \
    include/stdlib.h \
    include/malloc.h \
    include/math.h \
    include/string.h \
    include/pthread.h \
    include/time.h \
    include/utime.h \
    include/sched.h \
    include/types.h \
    include/cellstatus.h \
    include/gcm_tool.h \
    include/mt19937.h \
    include/mspace.h \
    include/np.h \
    include/sysutil_oskdialog.h \
    include/sys/lv2_types.h \
    include/sys/lv2_syscall.h \
    include/sys/ppu-asm.h \
    include/sys/heap.h \
    include/sys/spu_image.h \
    include/sys/raw_spu.h \
    include/cell/keyboard/error.h \
    include/cell/mouse/error.h \
    include/sys/fixed_addr.h \
    include/sys/sys_fixed_addr.h \
    include/sys/timer.h \
    include/sys/vm.h \
    include/edge/edge_stdint.h \
    include/edge/edge_stdbool.h \
    include/edge/edge_printf.h \
    include/edge/edge_assert.h \
    include/edge/edge_dma.h \
    include/edge/edge_atomic.h \
    include/edge/edge_version.h \
    include/edge/geom/edgegeom_attributes.h \
    include/edge/geom/edgegeom_structs.h \
    include/edge/libedgegeomtool/libedgegeomtool.h \
    include/edge/libedgegeomtool/libedgegeomtool_wrap.h \
    include/edge/libedgeanimtool/libedgeanimtool_animation.h \
    include/edge/libedgeanimtool/libedgeanimtool_argparser.h \
    include/edge/libedgeanimtool/libedgeanimtool_bitpacking.h \
    include/edge/libedgeanimtool/libedgeanimtool_bitstream.h \
    include/edge/libedgeanimtool/libedgeanimtool_common.h \
    include/edge/libedgeanimtool/libedgeanimtool_filewriter.h \
    include/edge/libedgeanimtool/libedgeanimtool_hashlist.h \
    include/edge/libedgeanimtool/libedgeanimtool_logging.h \
    include/edge/libedgeanimtool/libedgeanimtool_skeleton.h \
    include/edge/anim/edgeanim_common.h \
    include/edge/anim/edgeanim_macros.h \
    include/edge/anim/edgeanim_ppu.h \
    include/edge/anim/edgeanim_structs.h \
    include/edge/anim/edgeanim_structs_ps3.h \
    include/edge/post/edgepost.h \
    include/edge/post/edgepost_mlaa.h \
    include/edge/post/edgepost_ppu.h \
    include/edge/post/edgepost_mlaa_handler_ppu.h \
    include/edge/zlib/edgezlib_aligned.h \
    include/edge/zlib/edgezlib_inflate_queue_element.h \
    include/edge/zlib/edgezlib_deflate_queue_element.h \
    include/edge/zlib/edgezlib_ppu.h \
    include/edge/lzma/edgelzma_aligned.h \
    include/edge/lzma/edgelzma_inflate_queue_element.h \
    include/edge/lzo/edgelzo_aligned.h \
    include/edge/lzo/edgelzo1x_inflate_queue_element.h \
    include/edge/lzo/edgelzo1x_deflate_queue_element.h \
    include/edge/lzma/edgelzma_ppu.h \
    include/edge/lzo/edgelzo_ppu.h \
    include/cell/hash/libhash.h \
    include/cell/hash/libmd5.h \
    include/cell/hash/libmd5SPURS.h \
    include/cell/hash/libsha1.h \
    include/cell/hash/libsha1SPURS.h \
    include/cell/hash/libsha224.h \
    include/cell/hash/libsha224SPURS.h \
    include/cell/hash/libsha256.h \
    include/cell/hash/libsha256SPURS.h \
    include/cell/hash/libsha384.h \
    include/cell/hash/libsha384SPURS.h \
    include/cell/hash/libsha512.h \
    include/cell/hash/libsha512SPURS.h \
    include/sys/prx_module.h \
    include/sys/moduleexport.h \
    include/sys/file.h \
    include/sys/lv2_fs_ext.h \
    include/psl1ght/lv2/timer.h \
    include/psl1ght/lv2/net.h \
    include/net/socket.h \
    include/net/net.h \
    include/net/errno.h \
    include/net/netdb.h \
    include/sys/poll.h \
    include/sys/sys_time.h \
    include/sys/sys_types.h \
    include/sys/system_types.h \
    include/sys/integertypes.h \
    include/sys/types.h \
    include/sys/return_code.h \
    include/sys/prx_error.h \
    include/sys/mself_header.h \
    include/sys/thread.h \
    include/sys/ppu_thread.h \
    include/sys/fs.h \
    include/sys/fs_external.h \
    include/sys/fsw.h \
    include/sys/process.h \
    include/sys/heap_config.h \
    include/sys/memory.h \
    include/sys/mman.h \
    include/sys/ipc.h \
    include/sys/shm.h \
    include/dlfcn.h \
    include/sys/overlay.h \
    include/sys/ss_get_open_psid.h \
    include/sys/gpio.h \
    include/sys/deci3.h \
    include/sys/io_buffer.h \
    include/sys/trace.h \
    include/sys/rsx.h \
    include/sys/storage.h \
    include/sys/gamepad_ycon.h \
    include/sys/bdemu.h \
    include/sys/dbg.h \
    include/sys/socket.h \
    include/sys/ioctl.h \
    include/net/if.h \
    include/ifaddrs.h \
    include/sys/select.h \
    include/poll.h \
    include/net/poll.h \
    include/net/select.h \
    include/sys/stat.h \
    include/sys/synchronization.h \
    include/sys/random_number.h \
    include/sys/spinlock.h \
    include/sys/mempool.h \
    include/sys/mutex.h \
    include/sys/cond.h \
    include/sys/event_queue.h \
    include/sys/sem.h \
    include/sys/systime.h \
    include/sys/spu.h \
    include/sys/prx.h \
    include/sys/tty.h \
    include/sys/interrupt.h \
    include/lv2/prx.h \
    include/lv2/mutex.h \
    include/lv2/cond.h \
    include/sys/time_util.h \
    include/sys/paths.h \
    include/sysutil/sysutil_sysparam.h \
    include/sysutil/sysutil_savedata.h \
    include/sysutil/sysutil_msgdialog.h \
    include/sysutil/sysutil_remoteplay.h \
    include/sysutil/sysutil_licensearea.h \
    include/sysutil/sysutil_game_exec.h \
    include/sysutil/sysutil_game_common.h \
    include/sysutil/sysutil_sysconf_ext.h \
    include/sysutil/sysutil_cross_controller.h \
    include/sysutil/sysutil_photo_decode.h \
    include/sysutil/sysutil_photo_export.h \
    include/sysutil/sysutil_photo_import.h \
    include/sysutil/sysutil_video_export.h \
    include/sysutil/sysutil_video_upload.h \
    include/sysutil/sysutil_print.h \
    include/sysutil/sysutil_rec.h \
    include/sysutil/sysutil_userinfo.h \
    include/sysutil/sysutil_bgdl.h \
    include/sysutil/sysutil_webbrowser.h \
    include/sysutil/sysutil_subdisplay.h \
    include/sysutil/sysutil_screenshot.h \
    include/sysutil/sysutil_imejp.h \
    include/sysutil/sysutil_gamecontent.h \
    include/sysutil/sysutil_syscache.h \
    include/sysutil/sysutil_music_decode2.h \
    include/sysutil/sysutil_music_playback_common.h \
    include/sysutil/sysutil_ap.h \
    include/sysutil/sysutil_avc2.h \
    include/sysutil/sysutil_avc2_video.h \
    include/sysutil/sysutil_bgmplayback.h \
    include/sysutil/sysutil_gameupdate.h \
    include/sysutil/sysutil_music.h \
    include/sysutil/sysutil_music2.h \
    include/sysutil/sysutil_music_decode.h \
    include/sysutil/sysutil_music_export.h \
    include/sysutil/sysutil_oskdialog_ext.h \
    include/sysutil/sysutil_search_types.h \
    include/sysutil/sysutil_storagedata.h \
    include/sysutil/sysutil_sysconf.h \
    include/sysutil/video.h \
    include/arpa/inet.h \
    include/netdb.h \
    include/netex/net.h \
    include/netex/sockinfo.h \
    include/netex/errno.h \
    include/netex/ifctl.h \
    include/netex/libnetctl.h \
    include/netinet/in.h \
    include/netinet/ip.h \
    include/netinet/icmp.h \
    include/netinet/tcp.h \
    include/cell/cell.h \
    include/cell/atomic.h \
    include/cell/swcache.h \
    include/cell/swcache/define.h \
    include/cell/swcache/error.h \
    include/cell/swcache/types.h \
    include/cell/swcache/default_cache.h \
    include/cell/swcache/DMA_tag.h \
    include/cell/swcache/cam.h \
    include/cell/swcache/pointer.h \
    include/cell/swcache/variable.h \
    include/cell/swcache/patch_object.h \
    include/cell/swcache/patch_vtable.h \
    include/cell/pad.h \
    include/cell/pad/error.h \
    include/cell/pad/libpad.h \
    include/cell/pad/libpad_dbg.h \
    include/cell/pad/pad_codes.h \
    include/cell/error.h \
    include/cell/jdl.h \
    include/cell/gcm.h \
    include/cell/gcm_pm.h \
    include/cell/gcm/gcm_enum.h \
    include/cell/gcm/gcm_error.h \
    include/cell/gcm/gcm_gpad.h \
    include/cell/gcm/gcm_methods.h \
    include/cell/gcm/gcm_cmd_overloads.h \
    include/cell/gcm/gcm_cg_bridge.h \
    include/cell/gcm/gcm_state_native.h \
    include/cell/gcm/gcm_fp_control.h \
    include/cell/gcm/gcm_tex_bridge.h \
    include/cell/gcm/gcm_command_c.h \
    include/cell/gcm/gcm_command_link.h \
    include/cell/gcm/gcm_command_cpp_explicit.h \
    include/cell/gcm/gcm_command_inline.h \
    include/cell/gcm/gcm_measure.h \
    include/cell/gcm/gcm_measure_variable.h \
    include/cell/gcm/gcm_segment.h \
    include/cell/gcm/gcm_spu_prepare.h \
    include/cell/gcm/ps3tc_gcm_labels.h \
    include/cell/gcm/ps3tc_gcm_spu_room.h \
    include/cell/gcm/ps3tc_gcm_flip.h \
    include/cell/gcm/gcm_swizzle_func.h \
    include/cell/gcm/gcm_method_data.h \
    include/cell/gcm/gcm_struct.h \
    include/cell/gcm/gcm_debug.h \
    include/cell/cell_video_out.h \
    include/cell/cell_audio_out.h \
    include/cell/cell_audio_in.h \
    include/cell/cell_fs.h \
    include/cell/fs/cell_fs_file_api.h \
    include/cell/fs/cell_fs_errno.h \
    include/cell/dbgrsx.h \
    include/cell/dbgrsx/dbgrsx_enum.h \
    include/cell/dbgrsx/dbgrsx_error.h \
    include/cell/dbgrsx/dbgrsx_struct.h \
    include/cell/dbgrsx/dbgrsx_bundle_state_struct.h \
    include/cell/dbg.h \
    include/cell/dbgfont.h \
    include/cell/sysutil.h \
    include/cell/libnetctl.h \
    include/cell/libnet.h \
    include/cell/ssl.h \
    include/cell/ssl/ssl.h \
    include/cell/ssl/cert.h \
    include/cell/ssl/error.h \
    include/cell/http.h \
    include/cell/http/error.h \
    include/cell/http/util.h \
    include/cell/http/init.h \
    include/cell/http/proxy.h \
    include/cell/http/cookie.h \
    include/cell/http/client.h \
    include/cell/http/transaction.h \
    include/cell/http/request.h \
    include/cell/http/response.h \
    include/cell/np.h \
    include/cell/np/common.h \
    include/cell/np/error.h \
    include/cell/np/init.h \
    include/cell/np/basic.h \
    include/cell/np/friendlist.h \
    include/cell/np/manager.h \
    include/cell/np/signaling.h \
    include/cell/np/lookup.h \
    include/cell/np/profile.h \
    include/cell/np/drm.h \
    include/cell/np/custom_menu.h \
    include/cell/np/score.h \
    include/cell/np/commerce.h \
    include/cell/np/matching.h \
    include/cell/np/clans.h \
    include/cell/np/commerce2.h \
    include/cell/np/tus.h \
    include/cell/np/np2.h \
    include/np/matching2.h \
    include/np/commerce2.h \
    include/np/drm.h \
    include/np/drm_inline.h \
    include/np/trophy.h \
    include/np/clans.h \
    include/np/basic.h \
    include/np/custom_menu.h \
    include/np/friendlist.h \
    include/np/lookup.h \
    include/np/manager.h \
    include/np/profile.h \
    include/np/ranking.h \
    include/np/signaling.h \
    include/np/sns.h \
    include/np/util.h \
    include/np/auth_oauth.h \
    include/cell/np2/init.h \
    include/cell/np2/matching2.h \
    include/cell/np/trophy.h \
    include/cell/np/sns.h \
    include/cell/np/util.h \
    include/cell/msg_dialog.h \
    include/cell/sysutil_sysparam.h \
    include/cell/sysutil_savedata.h \
    include/cell/sysutil_gameupdate.h \
    include/cell/sysutil_userinfo.h \
    include/cell/libkey2char.h \
    include/cell/font.h \
    include/cell/fontFT.h \
    include/cell/font/error.h \
    include/cell/font/ps3fontset.h \
    include/cell/font/libfont.h \
    include/cell/font/libfontFT.h \
    include/cell/sysutil_bgdl.h \
    include/cell/sysutil_webbrowser.h \
    include/cell/usbpspcm.h \
    include/cell/sysutil_gamecontent.h \
    include/cell/sysutil_screenshot.h \
    include/cell/sysutil_oskdialog.h \
    include/cell/sysutil_bgmplayback.h \
    include/cell/sysutil_syscache.h \
    include/cell/sysutil_sysconf.h \
    include/cell/sysutil_storagedata.h \
    include/cell/sysutil_avc.h \
    include/cell/sysutil_game_internal.h \
    include/cell/rtc.h \
    include/cell/rtc/error.h \
    include/cell/rtc/rtcsvc.h \
    include/cell/face.h \
    include/cell/face/error.h \
    include/cell/face/face.h \
    include/cell/face/util.h \
    include/cell/rudp.h \
    include/cell/sync.h \
    include/cell/sync/barrier.h \
    include/cell/sync/barrier_types.h \
    include/cell/sync/error.h \
    include/cell/sync/lfqueue.h \
    include/cell/sync/lfqueue_types.h \
    include/cell/sync/mutex.h \
    include/cell/sync/mutex_types.h \
    include/cell/sync/queue.h \
    include/cell/sync/queue_types.h \
    include/cell/sync/rwm.h \
    include/cell/sync/rwm_types.h \
    include/cell/sync2.h \
    include/cell/sync2/types.h \
    include/cell/sync2/version.h \
    include/cell/sync2/error.h \
    include/cell/sync2/thread_types.h \
    include/cell/sync2/thread.h \
    include/cell/sync2/mutex_types.h \
    include/cell/sync2/mutex.h \
    include/cell/sync2/cond_types.h \
    include/cell/sync2/cond.h \
    include/cell/sync2/queue_types.h \
    include/cell/sync2/queue.h \
    include/cell/sync2/semaphore_types.h \
    include/cell/sync2/semaphore.h \
    include/cell/sheap.h \
    include/cell/sheap/error.h \
    include/cell/sheap/sheap_base.h \
    include/cell/sheap/sheap_types.h \
    include/cell/sheap/key_sheap.h \
    include/cell/sheap/key_sheap_barrier.h \
    include/cell/sheap/key_sheap_buffer.h \
    include/cell/sheap/key_sheap_mutex.h \
    include/cell/sheap/key_sheap_queue.h \
    include/cell/sheap/key_sheap_rwm.h \
    include/cell/sheap/key_sheap_semaphore.h \
    include/cell/sysutil_ap.h \
    include/np/common.h \
    include/np/error.h \
    include/np/ticket.h \
    include/np/tustorage.h \
    include/cell/sysutil_remoteplay.h \
    include/cell/sysutil_licensearea.h \
    include/cell/sysutil_game_exec.h \
    include/cell/sysutil_sysconf_ext.h \
    include/cell/sysutil_cross_controller.h \
    include/cell/sysutil_photo_decode.h \
    include/cell/sysutil_photo_export.h \
    include/cell/sysutil_photo_import.h \
    include/cell/sysutil_video_export.h \
    include/cell/sysutil_video_upload.h \
    include/cell/sysutil_print.h \
    include/cell/sysutil_rec.h \
    include/cell/audio.h \
    include/cell/mixer.h \
    include/cell/mstream.h \
    include/cell/msmp3dec_SPURS.h \
    include/cell/control_console.h \
    include/cell/console/plugins/variable_tracker.h \
    include/cell/console/plugins/performance_data.h \
    include/cell/console/plugins/screen_shot.h \
    include/cell/mixer/define.h \
    include/cell/mixer/error.h \
    include/cell/snd3.h \
    include/cell/snd3/snd3_internal.h \
    include/common/sdhd3.h \
    include/cell/voice.h \
    include/cell/voiceTypes.h \
    include/cell/fontGcm.h \
    include/cell/mic.h \
    include/cell/mic/define.h \
    include/cell/mic/error.h \
    include/cell/mic/interface.h \
    include/sysutil_avc2.h \
    include/sysutil_avc2_video.h \
    include/cell/sysutil_avc2.h \
    include/cell/sysutil_avc2_video.h \
    include/cell/camera.h \
    include/cell/gem.h \
    include/cell/gem/libgem.h \
    include/cell/resc.h \
    include/cell/ovis.h \
    include/cell/ovis/types.h \
    include/cell/ovis/util.h \
    include/cell/ovis/error.h \
    include/cell/perf/performance.h \
    include/cell/pngdec.h \
    include/cell/sysmodule.h \
    include/cell/l10n.h \
    include/cell/sysutil_subdisplay.h \
    include/cell/sysutil_music.h \
    include/cell/sysutil_music_decode.h \
    include/cell/sysutil_music_decode2.h \
    include/cell/sysutil_music_export.h \
    include/cell/sysutil_imejp.h \
    include/cell/codec.h \
    include/cell/codec/jpgdec.h \
    include/cell/codec/pngdec.h \
    include/cell/cgb.h \
    include/cell/spurs.h \
    include/cell/spudll.h \
    include/cell/spudll/error.h \
    include/cell/spudll/spudll_types.h \
    include/cell/spurs/types.h \
    include/cell/spurs/common.h \
    include/cell/spurs/control.h \
    include/cell/spurs/ready_count.h \
    include/cell/spurs/policy_module2.h \
    include/cell/spurs/trace.h \
    include/cell/spurs/trace_types.h \
    include/cell/spurs/system_workload.h \
    include/cell/spurs/system_workload_types.h \
    include/cell/spurs/task_types.h \
    include/cell/spurs/task.h \
    include/cell/spurs/workload.h \
    include/cell/spurs/barrier.h \
    include/cell/spurs/event_flag.h \
    include/cell/spurs/queue.h \
    include/cell/spurs/semaphore.h \
    include/cell/spurs/exception_types.h \
    include/cell/spurs/exception.h \
    include/cell/spurs/version.h \
    include/cell/spurs/error.h \
    include/cell/spurs/job_commands.h \
    include/cell/spurs/job_descriptor.h \
    include/cell/spurs/job_guard.h \
    include/cell/spurs/job_chain_types.h \
    include/cell/spurs/job_chain.h \
    include/cell/spurs/barrier_types.h \
    include/cell/spurs/event_flag_types.h \
    include/cell/spurs/lfqueue_types.h \
    include/cell/spurs/policy_module_types.h \
    include/cell/spurs/queue_types.h \
    include/cell/spurs/semaphore_types.h \
    include/cell/spurs/task_exit_code_types.h \
    include/cell/spurs/workload_types.h \
    include/cell/spurs/exception_common_types.h \
    include/cell/spurs/types_cpp.h \
    include/cell/spurs/task_types_cpp.h \
    include/cell/spurs/task1_types_cpp.h \
    include/cell/spurs/job_chain_types_cpp.h \
    include/cell/spurs/job_context_types.h \
    include/hl/spurs.h \
    include/sce/hl/spurs/define.h \
    include/sce/hl/spurs/spurs.h \
    include/sce/hl/spurs/taskset.h \
    include/sce/hl/spurs/task_elf.h \
    include/sce/hl/spurs/task.h \
    include/sce/hl/spurs/event_flag.h \
    include/sce/hl/spurs/job.h \
    include/sce/hl/spurs/job_chain.h \
    include/sce/hl/spurs/job_guard.h \
    include/sce/hl/spurs/command_list_dispatcher.h \
    include/sce/hl/spurs/HLSpursDefine.h \
    include/sce/hl/spurs/HLSpurs.h \
    include/sce/hl/spurs/HLSpursTaskset.h \
    include/sce/hl/spurs/HLSpursTaskElf.h \
    include/sce/hl/spurs/HLSpursTask.h \
    include/sce/hl/spurs/HLSpursEventFlag.h \
    include/sce/hl/spurs/HLSpursJobDescriptor.h \
    include/sce/hl/spurs/HLSpursJobCommand.h \
    include/sce/hl/spurs/HLSpursJobNotification.h \
    include/sce/hl/spurs/HLSpursJobChain.h \
    include/sce/hl/spurs/HLSpursJobGuard.h \
    include/sce/hl/spurs/HLSpursCommandListDispatcher.h \
    include/cell/spurs/job_queue_define.h \
    include/cell/spurs/job_queue_types.h \
    include/cell/spurs/job_queue_cpp_types.h \
    include/cell/spurs/job_queue_port_types.h \
    include/cell/spurs/job_queue_port_cpp_types.h \
    include/cell/spurs/job_queue_port2_types.h \
    include/cell/spurs/job_queue_port2_cpp_types.h \
    include/cell/spurs/job_queue.h \
    include/cell/spurs/job_queue_port.h \
    include/cell/spurs/job_queue_port2.h \
    include/cell/spurs/job_queue_semaphore.h \
    include/cell/spurs/task_exit_code.h \
    include/cell/spurs/policy_module.h \
    include/cell/spurs/lv2_event_queue.h \
    include/cell/spurs/lfqueue.h \
    include/cell/fiber.h \
    include/cell/fiber/error.h \
    include/cell/fiber/version.h \
    include/cell/fiber/spu_context_types.h \
    include/cell/fiber/ppu_context_types.h \
    include/cell/fiber/ppu_fiber_types.h \
    include/cell/fiber/ppu_fiber_trace_types.h \
    include/cell/fiber/user_scheduler_types.h \
    include/cell/fiber/ppu_initialize.h \
    include/cell/fiber/ppu_context.h \
    include/cell/fiber/ppu_fiber.h \
    include/cell/fiber/user_scheduler.h \
    include/cell/fiber/ppu_fiber_worker_control.h \
    include/cell/fiber/ppuUtilDefine.h \
    include/cell/fiber/ppuUtilRuntime.h \
    include/cell/usbd.h \
    include/cell/usbd/usb.h \
    include/cell/usbd/libusbd.h \
    include/cell/usbd/error.h \
    include/cell/codec/dmux.h \
    include/cell/codec/dmux_pamf.h \
    include/cell/codec/types.h \
    include/cell/codec/ac3_adapter.h \
    include/cell/codec/pamf.h \
    include/cell/codec/adec.h \
    include/cell/codec/adec_celp.h \
    include/cell/codec/adec_celp8.h \
    include/cell/codec/vdec.h \
    include/cell/codec/vdec_avc.h \
    include/cell/codec/vdec_mpeg2.h \
    include/cell/codec/vdec_divx.h \
    include/cell/codec/lpcm_adapter.h \
    include/cell/codec/at3_adapter.h \
    include/cell/codec/mp3_adapter.h \
    include/cell/codec/atx_adapter.h \
    include/cell/codec/adec_m4aac.h \
    include/cell/codec/mpegbc_adapter.h \
    include/cell/codec/adec_base.h \
    include/cell/vpost.h \
    include/cell/codec/libatrac3plus.h \
    include/cell/codec/libatrac3multi.h \
    include/cell/codec/celpenc.h \
    include/cell/codec/celp8enc.h \
    include/cell/codec/pngcom.h \
    include/cell/codec/pngenc.h \
    include/cell/codec/jpgenc.h \
    include/cell/codec/gifdec.h \
    include/cell/sail.h \
    include/cell/sail/common.h \
    include/cell/sail/player.h \
    include/cell/sail/source.h \
    include/cell/sail/descriptor.h \
    include/cell/sail/mp4.h \
    include/cell/sail/avi.h \
    include/cell/sail/converter.h \
    include/cell/sail/profile.h \
    include/cell/sail/au_receiver.h \
    include/cell/sail/sound_adapter.h \
    include/cell/sail/graphics_adapter.h \
    include/cell/sail/renderer_audio.h \
    include/cell/sail/renderer_video.h \
    include/cell/sail/feeder_audio.h \
    include/cell/sail/feeder_video.h \
    include/cell/sail/common_rec.h \
    include/cell/sail/muxer.h \
    include/cell/sail/recorder.h \
    include/cell/sail_rec.h \
    include/cell/sysutil_oskdialog_ext.h \
    include/cell/sysutil_search.h \
    include/sysutil/sysutil_oskdialog.h \
    include/sysutil/sysutil_search.h \
    include/cell/sysutil_search_types.h \
    include/sys/crashdump.h \
    include/cell/trace/trace_types.h \
    include/sys/spu_initialize.h \
    include/sys/spu_thread.h \
    include/sys/spu_thread_group.h \
    include/sys/spu_utility.h \
    include/spu_printf.h \
    include/libm_sysnames.h \
    include/simdmath.h \
    include/sdk_version.h \
    include/vectormath_aos.h \
    include/vectormath/cpp/boolInVec.h \
    include/vectormath/cpp/floatInVec.h \
    include/vectormath/cpp/mat_aos.h \
    include/vectormath/cpp/quat_aos.h \
    include/vectormath/cpp/vec_aos.h \
    include/vectormath/cpp/vecidx_aos.h \
    include/vectormath/cpp/vectormath_aos.h \
    include/vectormath/cpp/vectormath_soa.h \
    include/vectormath/cpp/vec_soa.h \
    include/vectormath/cpp/mat_soa.h \
    include/vectormath/cpp/quat_soa.h \
    include/vectormath/c/vec_soa.h \
    include/vectormath/c/mat_soa.h \
    include/vectormath/c/quat_soa.h \
    include/vectormath/c/vectormath_soa.h \
    include/vectormath/c/vec_soa_v.h \
    include/vectormath/c/mat_soa_v.h \
    include/vectormath/c/quat_soa_v.h \
    include/vectormath/c/vectormath_soa_v.h \
    include/vectormath/scalar/c/mat_aos.h \
    include/vectormath/scalar/c/mat_aos_v.h \
    include/vectormath/scalar/c/quat_aos.h \
    include/vectormath/scalar/c/quat_aos_v.h \
    include/vectormath/scalar/c/vec_aos.h \
    include/vectormath/scalar/c/vec_aos_v.h \
    include/vectormath/scalar/c/vectormath_aos.h \
    include/vectormath/scalar/c/vectormath_aos_v.h \
    include/vectormath/scalar/cpp/boolInVec.h \
    include/vectormath/scalar/cpp/floatInVec.h \
    include/vectormath/scalar/cpp/mat_aos.h \
    include/vectormath/scalar/cpp/quat_aos.h \
    include/vectormath/scalar/cpp/vec_aos.h \
    include/vectormath/scalar/cpp/vectormath_aos.h \
    include/vectormath/c/vec_aos_v.h \
    include/vectormath/c/mat_aos_v.h \
    include/vectormath/c/quat_aos_v.h \
    include/vectormath/c/vectormath_aos_v.h \
    include/vectormath/LICENSE \
    include/sys/cdefs.h \
    include/sys/event.h \
    include/sys/sce_cdefs.h \
    include/sysutil/sysutil_common.h \
    include/cell/keyboard.h \
    include/cell/keyboard/kb_codes.h \
    include/cell/keyboard/libkb.h \
    include/cell/mouse.h \
    include/io/mouse.h \
    include/cell/mouse/mouse_codes.h \
    include/cell/mouse/libmouse.h \
    include/cell/padfilter.h \
    include/rsx/commands.h \
    include/rsx/commands_inc.h \
    include/rsx/gcm_sys.h \
    include/rsx/mm.h \
    include/rsx/ps3tc_mm_lasterror.h \
    include/rsx/nv40.h \
    include/rsx/resc.h \
    include/rsx/rsx.h \
    include/rsx/rsx_function_macros.h \
    include/rsx/rsx_program.h \
    include/PSGL/psgl.h \
    include/PSGL/psglu.h \
    include/PSGL/export.h \
    include/PSGL/report.h \
    include/PSGL/deprecated.h \
    include/GLES/gl.h \
    include/GLES/glext.h \
    include/Cg/cg.h \
    include/Cg/cgBinary.h \
    include/Cg/cgGL.h \
    include/Cg/cgc.h \
    include/Cg/cgGL_profiles.h \
    include/Cg/cg_bindlocations.h \
    include/Cg/cg_datatypes.h \
    include/Cg/cg_enums.h \
    include/Cg/cg_errors.h \
    include/Cg/cg_profiles.h \
    include/Cg/cg_types.h \
    include/Cg/NV/cg.h \
    include/Cg/NV/cgGL.h \
    include/Cg/NV/cgGL_profiles.h \
    include/Cg/NV/cg_bindlocations.h \
    include/Cg/NV/cg_datatypes.h \
    include/Cg/NV/cg_enums.h \
    include/Cg/NV/cg_errors.h \
    include/Cg/NV/cg_profiles.h \
    include/Cg/NV/cg_types.h \
    include/cell/cgb/cgb_levelc.h \
    include/cell/cgb/cgb_struct.h \
    include/cell/sscgpu.h \
    include/cell/daisy.h \
    include/cell/daisy/daisy_defs.h \
    include/cell/daisy/return_code.h \
    include/cell/daisy/error.h \
    include/cell/daisy/lock.h \
    include/cell/daisy/buffer.h \
    include/cell/daisy/local_buffer.h \
    include/cell/daisy/qctl.h \
    include/cell/daisy/lqctl.h \
    include/cell/daisy/pipe.h \
    include/cell/daisy/sync_pipe.h \
    include/cell/daisy/sync_pipe_interlock.h \
    include/cell/daisy/lfqueue2_types.h \
    include/cell/daisy/ato_qctl.h \
    include/simdmath/fastf4.h

SUBLIBS := libgcm_cmd librsx libdbgfont libspurs_task libsputhread libspurs_job libspurs_jq libdaisy libdma libgcm_spu_cmd libgcm_spu libfiber libatomic libsheap libsync2 libsync liblv2 libface libperf libmixer libsnd3 libmstream libcontrol_console libmt19937 libpadfilter libhash libdbg libfontGcm libdbgrsx libcgb libPSGL libPSGLFX_stub libPSGLU libsscgpu libspuPSGL libsimdmath libm_sysnames libedge libovis libps3dkprof

# Headers shared across PPU + SPU sides - the SPU job runtime needs to
# see the same CellSpursJobHeader / CellSpursJobContext2 / error-code
# definitions the PPU control surface uses.  These get installed into
# both $(PS3DK)/ppu/include/ (via HEADERS) and $(PS3DK)/spu/include/
# (via this list).
SHARED_SPURS_SPU_HEADERS := \
    include/edge/edge_stdint.h \
    include/edge/edge_stdbool.h \
    include/edge/edge_printf.h \
    include/edge/edge_assert.h \
    include/edge/edge_dma.h \
    include/edge/edge_atomic.h \
    include/edge/edge_version.h \
    include/edge/geom/edgegeom_attributes.h \
    include/edge/geom/edgegeom_structs.h \
    include/edge/anim/edgeanim_common.h \
    include/edge/anim/edgeanim_macros.h \
    include/edge/anim/edgeanim_structs.h \
    include/edge/anim/edgeanim_structs_ps3.h \
    include/edge/post/edgepost.h \
    include/edge/post/edgepost_mlaa.h \
    include/edge/zlib/edgezlib_aligned.h \
    include/edge/zlib/edgezlib_inflate_queue_element.h \
    include/edge/zlib/edgezlib_deflate_queue_element.h \
    include/edge/lzma/edgelzma_aligned.h \
    include/edge/lzma/edgelzma_inflate_queue_element.h \
    include/edge/lzo/edgelzo_aligned.h \
    include/edge/lzo/edgelzo1x_inflate_queue_element.h \
    include/edge/lzo/edgelzo1x_deflate_queue_element.h \
    include/cell/ovis/types.h \
    include/cell/daisy/lfqueue2_types.h \
    include/cell/daisy/ato_qctl.h \
    include/cell/daisy.h \
    include/cell/daisy/daisy_defs.h \
    include/cell/daisy/return_code.h \
    include/cell/daisy/error.h \
    include/cell/daisy/lock.h \
    include/cell/daisy/buffer.h \
    include/cell/daisy/local_buffer.h \
    include/cell/daisy/qctl.h \
    include/cell/daisy/lqctl.h \
    include/cell/daisy/pipe.h \
    include/cell/daisy/sync_pipe.h \
    include/cell/daisy/sync_pipe_interlock.h \
    include/simdmath/fastf4.h \
    include/cell/sync2/types.h \
    include/cell/sync2/version.h \
    include/cell/sync2/error.h \
    include/cell/sync2/thread_types.h \
    include/cell/sync2/mutex_types.h \
    include/cell/sync2/cond_types.h \
    include/cell/sync2/queue_types.h \
    include/cell/sync2/semaphore_types.h \
    include/cellstatus.h \
    include/sdk_version.h \
    include/simdmath.h \
    include/mt19937.h \
    include/cell/error.h \
    include/cell/fiber/error.h \
    include/cell/fiber/spu_context_types.h \
    include/cell/fiber/version.h \
    include/cell/fiber/ppu_context_types.h \
    include/cell/fiber/ppu_fiber_types.h \
    include/cell/fiber/ppu_fiber_worker_control.h \
    include/cell/sheap/error.h \
    include/cell/sheap/sheap_types.h \
    include/cell/jdl.h \
    include/cell/face.h \
    include/cell/face/error.h \
    include/cell/face/face.h \
    include/cell/face/util.h \
    include/cell/swcache.h \
    include/cell/swcache/define.h \
    include/cell/swcache/error.h \
    include/cell/swcache/types.h \
    include/cell/swcache/default_cache.h \
    include/cell/swcache/DMA_tag.h \
    include/cell/swcache/cam.h \
    include/cell/swcache/pointer.h \
    include/cell/swcache/variable.h \
    include/cell/swcache/patch_object.h \
    include/cell/swcache/patch_vtable.h \
    include/cell/spurs/types.h \
    include/cell/spurs/common.h \
    include/cell/spurs/exception_types.h \
    include/cell/spurs/job_descriptor.h \
    include/cell/spurs/job_commands.h \
    include/cell/spurs/job_chain_types.h \
    include/cell/spurs/error.h \
    include/cell/spurs/version.h \
    include/cell/spurs/job_queue_define.h \
    include/cell/spurs/job_queue_types.h \
    include/cell/spurs/job_queue_cpp_types.h \
    include/cell/spurs/job_queue_port_types.h \
    include/cell/spurs/job_queue_port_cpp_types.h \
    include/cell/spurs/job_queue_port2_types.h \
    include/cell/spurs/job_queue_port2_cpp_types.h \
    include/cell/spurs/job_queue.h \
    include/cell/spurs/job_queue_port.h \
    include/cell/spurs/job_queue_port2.h \
    include/cell/spurs/job_queue_semaphore.h \
    include/cell/spurs/task_types.h \
    include/cell/spurs/barrier.h \
    include/cell/spurs/event_flag.h \
    include/cell/spurs/queue.h \
    include/cell/spurs/job_guard.h \
    include/cell/spurs/semaphore.h \
    include/cell/spurs/task_exit_code.h \
    include/cell/spurs/policy_module.h \
    include/cell/spurs/lfqueue.h \
    include/cell/spurs/control.h \
    include/cell/spurs/ready_count.h \
    include/cell/spurs/policy_module2.h \
    include/cell/spurs/trace.h \
    include/cell/spurs/trace_types.h \
    include/cell/spurs/workload.h \
    include/cell/spurs/barrier_types.h \
    include/cell/spurs/event_flag_types.h \
    include/cell/spurs/lfqueue_types.h \
    include/cell/spurs/policy_module_types.h \
    include/cell/spurs/queue_types.h \
    include/cell/spurs/semaphore_types.h \
    include/cell/spurs/task_exit_code_types.h \
    include/cell/spurs/workload_types.h \
    include/cell/spurs/exception_common_types.h \
    include/cell/spurs/types_cpp.h \
    include/cell/spurs/task_types_cpp.h \
    include/cell/spurs/task1_types_cpp.h \
    include/cell/spurs/job_chain_types_cpp.h \
    include/cell/spurs/job_context_types.h \
    include/cell/trace/trace_types.h

# GCM headers shared with the SPU (<cell/gcm_spu.h>, libgcm_spu.a): the same
# files installed into $(PS3DK)/spu/include.  This is the closure of
# <cell/gcm.h> on the SPU after its __SPU__ guards, without the C library
# wrappers (stdio.h, sys/types.h, ...), which the SPU takes from its own
# newlib.  cell/error.h is already shared.  tests/sdk/gcm-spu-test.sh checks
# that this list is exactly that closure.
SHARED_GCM_SPU_HEADERS := \
    include/cell/gcm.h \
    include/cell/cgb/cgb_struct.h \
    include/cell/gcm/gcm_cg_bridge.h \
    include/cell/gcm/gcm_command_c.h \
    include/cell/gcm/gcm_command_cpp_explicit.h \
    include/cell/gcm/gcm_command_inline.h \
    include/cell/gcm/gcm_command_link.h \
    include/cell/gcm/gcm_debug.h \
    include/cell/gcm/gcm_enum.h \
    include/cell/gcm/gcm_fp_control.h \
    include/cell/gcm/gcm_methods.h \
    include/cell/gcm/gcm_state_native.h \
    include/cell/gcm/gcm_swizzle_func.h \
    include/cell/gcm/gcm_tex_bridge.h \
    include/cell/gcm/ps3tc_gcm_labels.h \
    include/cell/gcm/ps3tc_gcm_spu_room.h \
    include/ppu-types.h \
    include/rsx/commands.h \
    include/rsx/commands_inc.h \
    include/rsx/gcm_sys.h \
    include/rsx/mm.h \
    include/rsx/nv40.h \
    include/rsx/rsx.h \
    include/rsx/rsx_function_macros.h \
    include/rsx/rsx_program.h \
    libgcm_cmd/include/Cg/cg.h \
    libgcm_cmd/include/Cg/cgBinary.h \
    libgcm_cmd/include/cell/gcm/gcm_cg_func.h

# Scalar vector math (plain C / C++, no SIMD): one copy, installed into
# both ppu/include and spu/include.  Programs add <prefix>/include/vectormath
# to their include path and include <scalar/cpp/vectormath_aos.h>.
SHARED_VECTORMATH_SPU_HEADERS := \
    include/vectormath/scalar/c/mat_aos.h \
    include/vectormath/scalar/c/mat_aos_v.h \
    include/vectormath/scalar/c/quat_aos.h \
    include/vectormath/scalar/c/quat_aos_v.h \
    include/vectormath/scalar/c/vec_aos.h \
    include/vectormath/scalar/c/vec_aos_v.h \
    include/vectormath/scalar/c/vectormath_aos.h \
    include/vectormath/scalar/c/vectormath_aos_v.h \
    include/vectormath/scalar/cpp/boolInVec.h \
    include/vectormath/scalar/cpp/floatInVec.h \
    include/vectormath/scalar/cpp/mat_aos.h \
    include/vectormath/scalar/cpp/quat_aos.h \
    include/vectormath/scalar/cpp/vec_aos.h \
    include/vectormath/scalar/cpp/vectormath_aos.h

# SPU-only headers - installed to $(INSTALL_INC_SPU) but NOT to the
# PPU side.  These are SPU-flavored variants (e.g. the slim SPU
# spurs.h umbrella that omits PPU syscall surfaces).
SPU_ONLY_HEADERS := \
    include-spu/edge/dxt/edgedxt.h \
    include-spu/edge/geom/edgegeom.h \
    include-spu/edge/anim/edgeanim_spu.h \
    include-spu/edge/post/edgepost_spu.h \
    include-spu/edge/post/edgepost_framework_spu.h \
    include-spu/edge/post/edgepost_bloom.h \
    include-spu/edge/post/edgepost_convert.h \
    include-spu/edge/post/edgepost_dof.h \
    include-spu/edge/post/edgepost_ilr.h \
    include-spu/edge/post/edgepost_inplace_transpose.h \
    include-spu/edge/post/edgepost_mask.h \
    include-spu/edge/post/edgepost_mlaa_memory_layout.h \
    include-spu/edge/post/edgepost_motionblur.h \
    include-spu/edge/post/edgepost_resample.h \
    include-spu/edge/post/edgepost_rops.h \
    include-spu/edge/post/edgepost_rsxtile.h \
    include-spu/edge/geom/edgegeom_compress.h \
    include-spu/edge/geom/edgegeom_decompress.h \
    include-spu/edge/geom/edgegeom_stream.h \
    include-spu/edge/zlib/edgezlib_spu.h \
    include-spu/edge/lzma/edgelzma_spu.h \
    include-spu/edge/lzo/edgelzo_spu.h \
    include-spu/cell/spurs.h \
    include-spu/cell/daisy/remote_buffer.h \
    include-spu/cell/daisy/glue.h \
    include-spu/cell/daisy/priv_rw.h \
    include-spu/cell/daisy/seq_data.h \
    include-spu/cell/daisy/shm_rw.h \
    include-spu/cell/daisy/snr_qctl.h \
    include-spu/cell/daisy/stride_remote_buffer.h

# SPU-side headers: SIMD class wrappers (simd + bits/simd_*.h).
# Platform ABI convention is `target/spu/include/{simd,bits/simd_*.h}` and
# we mirror that under $(PS3DK)/spu/include/.
SPU_HEADERS := \
    include-spu/cell/ovis.h \
    include-spu/cell/ovis/auto.h \
    include-spu/cell/ovis/debug.h \
    include-spu/cell/ovis/mapper.h \
    include-spu/cell/ovis/error.h \
    include-spu/PSGL/spu_psgl.h \
    include-spu/simd \
    include-spu/bits/simd_scalars.h \
    include-spu/bits/simd_bool2.h \
    include-spu/bits/simd_bool4.h \
    include-spu/bits/simd_bool8.h \
    include-spu/bits/simd_bool16.h \
    include-spu/bits/simd_char16.h \
    include-spu/bits/simd_uchar16.h \
    include-spu/bits/simd_short8.h \
    include-spu/bits/simd_ushort8.h \
    include-spu/bits/simd_int4.h \
    include-spu/bits/simd_uint4.h \
    include-spu/bits/simd_llong2.h \
    include-spu/bits/simd_ullong2.h \
    include-spu/bits/simd_float4.h \
    include-spu/bits/simd_double2.h \
    include-spu/stdlib.h \
    include-spu/math.h \
    include-spu/cell/atomic.h \
    include-spu/cell/dma.h \
    include-spu/cell/mstream_effect.h \
    include-spu/cell/gcm_spu.h \
    include-spu/cell/gcm/gcm_spu_cmd.h \
    include-spu/cell/sync.h \
    include-spu/cell/sync/error.h \
    include-spu/cell/sync/barrier.h \
    include-spu/cell/sync/barrier_types.h \
    include-spu/cell/sync/queue.h \
    include-spu/cell/sync/queue_types.h \
    include-spu/cell/sync/mutex.h \
    include-spu/cell/sync/mutex_types.h \
    include-spu/cell/sync/rwm.h \
    include-spu/cell/sync/rwm_types.h \
    include-spu/cell/sync/lfqueue.h \
    include-spu/cell/sync/lfqueue_types.h \
    include-spu/cell/sync2.h \
    include-spu/cell/sync2/thread.h \
    include-spu/cell/sync2/mutex.h \
    include-spu/cell/sync2/cond.h \
    include-spu/cell/sync2/queue.h \
    include-spu/cell/sync2/semaphore.h \
    include-spu/cell/fiber.h \
    include-spu/cell/fiber/spu_context.h \
    include-spu/cell/fiber/ppu_fiber.h \
    include-spu/cell/fiber/ppuUtilDefine.h \
    include-spu/cell/fiber/ppuUtilRuntime.h \
    include-spu/cell/sheap.h \
    include-spu/cell/sheap/sheap_base.h \
    include-spu/cell/sheap/sheap_internal.h \
    include-spu/cell/sheap/key_sheap.h \
    include-spu/cell/sheap/key_sheap_buffer.h \
    include-spu/cell/sheap/key_sheap_mutex.h \
    include-spu/cell/sheap/key_sheap_barrier.h \
    include-spu/cell/sheap/key_sheap_queue.h \
    include-spu/cell/sheap/key_sheap_rwm.h \
    include-spu/cell/sheap/key_sheap_semaphore.h \
    include-spu/vectormath/c/mat_aos.h \
    include-spu/vectormath/c/quat_aos.h \
    include-spu/vectormath/c/vec_aos.h \
    include-spu/vectormath/c/vectormath_aos.h \
    include-spu/vectormath/cpp/boolInVec.h \
    include-spu/vectormath/cpp/floatInVec.h \
    include-spu/vectormath/cpp/mat_aos.h \
    include-spu/vectormath/cpp/quat_aos.h \
    include-spu/vectormath/cpp/vec_aos.h \
    include-spu/vectormath/cpp/vecidx_aos.h \
    include-spu/vectormath/cpp/vectormath_aos.h \
    include-spu/vectormath/cpp/vec_soa.h \
    include-spu/vectormath/cpp/mat_soa.h \
    include-spu/vectormath/cpp/quat_soa.h \
    include-spu/vectormath/cpp/vectormath_soa.h \
    include-spu/vectormath/c/vec_soa.h \
    include-spu/vectormath/c/mat_soa.h \
    include-spu/vectormath/c/quat_soa.h \
    include-spu/vectormath/c/vectormath_soa.h \
    include-spu/vectormath/c/vec_soa_v.h \
    include-spu/vectormath/c/mat_soa_v.h \
    include-spu/vectormath/c/quat_soa_v.h \
    include-spu/vectormath/c/vectormath_soa_v.h \
    include-spu/vectormath/c/vec_aos_v.h \
    include-spu/vectormath/c/mat_aos_v.h \
    include-spu/vectormath/c/quat_aos_v.h \
    include-spu/vectormath/c/vectormath_aos_v.h \
    include-spu/vectormath/LICENSE

.PHONY: all install clean version-header $(SUBLIBS) \
	install-stub-archives install-native-aliases install-manifest verify-install \
	install-spu-only-headers install-shared-gcm-spu-headers clean-stale-spu-spurs

all: $(SUBLIBS)

install: install-headers install-spu-headers install-shared-spurs-spu-headers install-shared-gcm-spu-headers install-spu-only-headers clean-stale-spu-spurs install-version install-sublibs install-stub-archives install-native-aliases install-manifest

install-headers:
	@for h in $(HEADERS); do \
	    rel="$${h#include/}"; \
	    dst="$(INSTALL_INC)/$$rel"; \
	    install -d "$$(dirname $$dst)"; \
	    install -m 0644 "$$h" "$$dst"; \
	    echo "  header  $$rel"; \
	done
	@echo "REPLACING ppu/include/rsx/rsx_function_macros.h with sdk/include/rsx (vendored copy at ppu/include/rsx/rsx_function_macros.h is NOT installed)"
	@echo "REPLACING ppu/include/rsx/gcm_sys.h with sdk/include/rsx (vendored copy at ppu/include/rsx/gcm_sys.h is NOT installed)"
	@echo "REPLACING ppu/include/net/socket.h with sdk/include/net (vendored copy at ppu/include/net/socket.h is NOT installed)"

install-spu-headers:
	@for h in $(SPU_HEADERS); do \
	    rel="$${h#include-spu/}"; \
	    dst="$(INSTALL_INC_SPU)/$$rel"; \
	    install -d "$$(dirname $$dst)"; \
	    install -m 0644 "$$h" "$$dst"; \
	    echo "  spu hdr $$rel"; \
	done

install-shared-spurs-spu-headers:
	@for h in $(SHARED_SPURS_SPU_HEADERS) $(SHARED_VECTORMATH_SPU_HEADERS); do \
	    rel="$${h#include/}"; \
	    dst="$(INSTALL_INC_SPU)/$$rel"; \
	    install -d "$$(dirname $$dst)"; \
	    install -m 0644 "$$h" "$$dst"; \
	    echo "  shared  $$rel (spu)"; \
	done

install-shared-gcm-spu-headers:
	@for h in $(SHARED_GCM_SPU_HEADERS); do \
	    rel="$${h#libgcm_cmd/}"; rel="$${rel#include/}"; \
	    dst="$(INSTALL_INC_SPU)/$$rel"; \
	    install -d "$$(dirname $$dst)"; \
	    install -m 0644 "$$h" "$$dst"; \
	    echo "  shared  $$rel (spu, gcm)"; \
	done

# SPU-only headers - installed from include-spu/ to the SPU sysroot.
# These are SPU-flavored variants (e.g. the slim spurs.h umbrella)
# that must not leak into the PPU include tree.
install-spu-only-headers:
	@for h in $(SPU_ONLY_HEADERS); do \
	    rel="$${h#include-spu/}"; \
	    dst="$(INSTALL_INC_SPU)/$$rel"; \
	    install -d "$$(dirname $$dst)"; \
	    install -m 0644 "$$h" "$$dst"; \
	    echo "  spu-only $$rel"; \
	done

# Remove stale PPU-only spurs sub-headers that may linger in the SPU
# sysroot from a prior install that installed a broader set.  The SPU
# umbrella excluded workload.h until it gained an SPU section (task.h now
# includes it), so nothing is stale today.
# NOTE: job_chain.h is intentionally kept - installed by libspurs_job.
clean-stale-spu-spurs:
	@stale=""; \
	for f in $$stale; do \
	    path="$(INSTALL_INC_SPU)/cell/spurs/$$f"; \
	    if test -f "$$path"; then \
	        rm -f "$$path"; \
	        echo "  cleaned stale spu $$f"; \
	    fi; \
	done

# cell/sdk_version.h is generated from the current git state at install
# time so every consumer sees the same version macros that the rest of
# the SDK was tagged at.  Also write a plain-text VERSION file at the
# install root for human/script consumers.
install-version:
	@install -d "$(INSTALL_INC)/cell"
	@"$(VERSION_SH)" --format=header > "$(INSTALL_INC)/cell/sdk_version.h"
	@install -d "$(INSTALL_INC_SPU)/cell"
	@install -m 0644 "$(INSTALL_INC)/cell/sdk_version.h" "$(INSTALL_INC_SPU)/cell/sdk_version.h"
	@echo "  header  cell/sdk_version.h (generated; ppu + spu)"
	@install -d "$(PS3DK)"
	@"$(VERSION_SH)" --format=plain > "$(PS3DK)/VERSION"
	@echo "  marker  $(PS3DK)/VERSION ($$(cat $(PS3DK)/VERSION))"

# Bail on first sublib failure.  A bare `for ... done` loop's exit
# status is the last iteration's, which silently masks earlier
# failures: a libgcm_cmd build break with libspurs_job succeeding
# afterwards looks like "make install" returning 0.  Explicit
# `|| exit 1` makes the loop fail-fast.
install-sublibs:
	@for lib in $(SUBLIBS); do \
	    echo "  sublib  $$lib"; \
	    $(MAKE) -C $$lib install || exit 1; \
	done

install-stub-archives:
	@echo "  stubs   build-cell-stub-archives"
	@PS3DEV="$(PS3DEV)" PS3DK="$(PS3DK)" "$(TOOLCHAIN_ROOT)/scripts/build-cell-stub-archives.sh"

install-native-aliases:
	@install -d "$(INSTALL_LIB)" "$(INSTALL_LIB_LP64)"
	@test -f "$(INSTALL_LIB)/libsysutil_stub.a" || { echo "missing $(INSTALL_LIB)/libsysutil_stub.a"; exit 1; }
	@test -f "$(INSTALL_LIB_LP64)/libsysutil_stub.a" || { echo "missing $(INSTALL_LIB_LP64)/libsysutil_stub.a"; exit 1; }
	@for d in "$(INSTALL_LIB)" "$(INSTALL_LIB_LP64)"; do \
	  for s in libsysutil_game_stub.a libsysutil_np_trophy_stub.a; do \
	    test -f "$$d/$$s" || { echo "missing $$d/$$s"; exit 1; }; \
	  done; \
	  rm -f "$$d/libsysutil.a"; \
	  printf '/* PSL1GHT name: everything PSL1GHT shipped in libsysutil, from the\n   cell-named stub archives (each function defined once). */\nINPUT ( -lsysutil_stub -lsysutil_game_stub -lsysutil_np_trophy_stub )\n' > "$$d/libsysutil.a"; \
	done
	@test -f "$(INSTALL_LIB)/liblv2.a" || { echo "missing $(INSTALL_LIB)/liblv2.a"; exit 1; }
	@test -f "$(INSTALL_LIB_LP64)/liblv2.a" || { echo "missing $(INSTALL_LIB_LP64)/liblv2.a"; exit 1; }
	@echo "  script  libsysutil.a -> sysutil + sysutil_game + sysutil_np_trophy stubs (ILP32 + LP64)"
	@test -f "$(INSTALL_LIB)/libdbgfont.a" || { echo "missing $(INSTALL_LIB)/libdbgfont.a"; exit 1; }
	@test -f "$(INSTALL_LIB_LP64)/libdbgfont.a" || { echo "missing $(INSTALL_LIB_LP64)/libdbgfont.a"; exit 1; }
	@ln -sfn libdbgfont.a "$(INSTALL_LIB)/libdbgfont_gcm.a"
	@ln -sfn libdbgfont.a "$(INSTALL_LIB_LP64)/libdbgfont_gcm.a"
	@echo "  alias   libdbgfont_gcm.a -> libdbgfont.a (ILP32 + LP64)"

install-manifest:
	@install -d "$(PS3DK)"
	@src_sha="$$(sha256sum include/sysutil/video.h | awk '{print $$1}')"; \
	  dst_sha="$$(sha256sum "$(INSTALL_INC)/sysutil/video.h" | awk '{print $$1}')"; \
	  test "$$src_sha" = "$$dst_sha" || { echo "installed sysutil/video.h sha mismatch"; exit 1; }; \
	  grep -qxF 'INPUT ( -lsysutil_stub -lsysutil_game_stub -lsysutil_np_trophy_stub )' "$(INSTALL_LIB)/libsysutil.a" || { echo "bad ILP32 libsysutil.a script"; exit 1; }; \
	  grep -qxF 'INPUT ( -lsysutil_stub -lsysutil_game_stub -lsysutil_np_trophy_stub )' "$(INSTALL_LIB_LP64)/libsysutil.a" || { echo "bad LP64 libsysutil.a script"; exit 1; }; \
	  test -f "$(INSTALL_LIB)/liblv2.a" || { echo "missing $(INSTALL_LIB)/liblv2.a"; exit 1; }; \
	  test -f "$(INSTALL_LIB_LP64)/liblv2.a" || { echo "missing $(INSTALL_LIB_LP64)/liblv2.a"; exit 1; }; \
	  test -f "$(INSTALL_LIB)/librsx.a" || { echo "missing $(INSTALL_LIB)/librsx.a"; exit 1; }; \
	  test -f "$(INSTALL_LIB_LP64)/librsx.a" || { echo "missing $(INSTALL_LIB_LP64)/librsx.a"; exit 1; }; \
	  { \
	    echo "schema=1"; \
	    echo "source_root=$(TOOLCHAIN_ROOT)"; \
	    printf "version="; "$(VERSION_SH)" --format=plain; \
	    echo "sysutil_video_sha256=$$src_sha"; \
	    echo "installed_sysutil_video_sha256=$$dst_sha"; \
	    echo "libsysutil_ilp32=script:sysutil,sysutil_game,sysutil_np_trophy"; \
	    echo "libsysutil_lp64=script:sysutil,sysutil_game,sysutil_np_trophy"; \
	    echo "liblv2_ilp32=present"; \
	    echo "liblv2_lp64=present"; \
	    echo "librsx_ilp32=present"; \
	    echo "librsx_lp64=present"; \
	  } > "$(INSTALL_MANIFEST).tmp"; \
	  mv "$(INSTALL_MANIFEST).tmp" "$(INSTALL_MANIFEST)"
	@echo "  marker  $(INSTALL_MANIFEST)"

verify-install:
	@test -f "$(INSTALL_MANIFEST)" || { echo "missing $(INSTALL_MANIFEST)"; exit 1; }
	@grep -qxF 'INPUT ( -lsysutil_stub -lsysutil_game_stub -lsysutil_np_trophy_stub )' "$(INSTALL_LIB)/libsysutil.a" || { echo "bad ILP32 libsysutil.a"; exit 1; }
	@grep -qxF 'INPUT ( -lsysutil_stub -lsysutil_game_stub -lsysutil_np_trophy_stub )' "$(INSTALL_LIB_LP64)/libsysutil.a" || { echo "bad LP64 libsysutil.a"; exit 1; }
	@test -f "$(INSTALL_LIB)/liblv2.a" || { echo "missing $(INSTALL_LIB)/liblv2.a"; exit 1; }
	@test -f "$(INSTALL_LIB_LP64)/liblv2.a" || { echo "missing $(INSTALL_LIB_LP64)/liblv2.a"; exit 1; }
	@test -f "$(INSTALL_LIB)/librsx.a" || { echo "missing $(INSTALL_LIB)/librsx.a"; exit 1; }
	@test -f "$(INSTALL_LIB_LP64)/librsx.a" || { echo "missing $(INSTALL_LIB_LP64)/librsx.a"; exit 1; }
	@echo "  verify  SDK install manifest + critical artifacts OK"

$(SUBLIBS):
	$(MAKE) -C $@

# libdbgfont's sources transitively include <Cg/cg.h>, which is
# installed by libgcm_cmd.  Force the order so a parallel `make all`
# can't race.
libdbgfont: libgcm_cmd

# libPSGLU includes <PSGL/psgl.h> transitively from <PSGL/psglu.h>.
# libPSGL must be installed first.
libPSGLU: libPSGL

# libmstream links its SPU worker against the in-tree libsputhread and
# libspurs_task archives.
libmstream: libsputhread libspurs_task

# libhash embeds SPU Task2 ELFs linked against libspurs_task.a.
libhash: libspurs_task

# So do the libraries of libedge; their tasks also use the lock-free queue of
# libsync.
libedge: libspurs_task libsync

clean:
	@for lib in $(SUBLIBS); do $(MAKE) -C $$lib clean || exit 1; done
