/* Forced include (-include) for the second sound board build (Manx TT's sound program, used for music):
 * renames every global of sndboard.c, scsp.c, m68k_rt.c and the generated 68000 code, so both boards link
 * into one program with their own state. Generated functions get their own prefix from
 * tools/m68krecomp.py --prefix manx_. */
#ifndef SND_MANX_NAMES_H
#define SND_MANX_NAMES_H
#define SND_MANX 1

#define snd_close_wav            manx_snd_close_wav
#define snd_headless             manx_snd_headless
#define snd_io_read              manx_snd_io_read
#define snd_io_write             manx_snd_io_write
#define snd_main_seconds         manx_snd_main_seconds
#define snd_queue_to_snd_count   manx_snd_queue_to_snd_count
#define snd_queue_to_snd_space   manx_snd_queue_to_snd_space
#define snd_recv_byte            manx_snd_recv_byte
#define snd_recv_pending         manx_snd_recv_pending
#define snd_scheduler            manx_snd_scheduler
#define snd_seconds              manx_snd_seconds
#define snd_send_byte            manx_snd_send_byte
#define snd_start                manx_snd_start
#define snd_started              manx_snd_started
#define snd_stats                manx_snd_stats
#define snd_underruns            manx_snd_underruns

#define scsp_init                manx_scsp_init
#define scsp_irq_lines           manx_scsp_irq_lines
#define scsp_midi_in             manx_scsp_midi_in
#define scsp_midi_out            manx_scsp_midi_out
#define scsp_midi_overflows      manx_scsp_midi_overflows
#define scsp_read                manx_scsp_read
#define scsp_sample              manx_scsp_sample
#define scsp_write               manx_scsp_write

#define m68k_bad_entry           manx_m68k_bad_entry
#define m68k_call                manx_m68k_call
#define m68k_event               manx_m68k_event
#define m68k_fatal               manx_m68k_fatal
#define m68k_reset               manx_m68k_reset
#define m68k_rte                 manx_m68k_rte
#define m68k_run                 manx_m68k_run
#define m68k_run_fn              manx_m68k_run_fn
#define m68k_set_sr              manx_m68k_set_sr
#define m68k_stop                manx_m68k_stop
#define m68k_trap                manx_m68k_trap
#define m68k_entries             manx_m68k_entries
#define m68k_entry_count         manx_m68k_entry_count

#endif
