"""Unit tests for physical-core affinity pinning in tests/use/actions_smoke.py."""
import ctypes as C
from ctypes import wintypes as W
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parent / 'use'))
import actions_smoke  # noqa: E402


def _fake_proc(pid, poll_values=None):
    proc = Mock()
    proc.pid = pid
    if poll_values is None:
        proc.poll.return_value = None
    else:
        proc.poll.side_effect = poll_values
    return proc


class SelectAffinityMaskTest(unittest.TestCase):
    def test_prefers_distinct_physical_cores_on_smt_topology(self):
        cores = [0x3, 0xC, 0x30, 0xC0, 0x300, 0xC00, 0x3000, 0xC000]
        mask = actions_smoke.select_affinity_mask(0xFFFF, cores, max_cores=2)
        self.assertEqual(mask, 0x5)
        self.assertEqual(mask.bit_count(), 2)
        self.assertEqual(mask & ~0xFFFF, 0)
        touched_cores = [c for c in cores if mask & c]
        self.assertEqual(len(touched_cores), 2)

    def test_respects_sparse_and_non_contiguous_proc_mask(self):
        cores = [0x3, 0xC, 0x30, 0xC0]
        self.assertEqual(actions_smoke.select_affinity_mask(0x00A8, cores, max_cores=2), 0x0028)
        self.assertEqual(actions_smoke.select_affinity_mask(0x0033, cores, max_cores=2), 0x0011)

    def test_handles_64bit_masks_above_bit_31(self):
        cores = [0x3 << 32, 0xC << 32, 0x3 << 48, 0xC << 48]
        proc_mask = (0xF << 32) | (0xF << 48)
        mask = actions_smoke.select_affinity_mask(proc_mask, cores, max_cores=2)
        self.assertEqual(mask, 0x5 << 32)
        self.assertEqual(mask.bit_count(), 2)

    def test_single_core_and_single_smt_core_fallbacks(self):
        self.assertEqual(actions_smoke.select_affinity_mask(0x1, [0x1], max_cores=2), 0x1)
        self.assertEqual(actions_smoke.select_affinity_mask(0x3, [0x3, 0xC], max_cores=2), 0x3)
        self.assertEqual(actions_smoke.select_affinity_mask(0xFF, [], max_cores=2), 0x3)
        self.assertEqual(actions_smoke.select_affinity_mask(0, [0x3, 0xC], max_cores=2), 0)

    def test_physical_core_masks_parses_hybrid_efficiency_and_group_filter(self):
        rec_size = C.sizeof(actions_smoke._CoreRelationship)
        records = [
            # E-core in group 0 (efficiency 0)
            (0, rec_size, 0, 0x3, 0),
            # P-core in group 1 (different group, must be ignored when querying group 0)
            (0, rec_size, 1, 0xC, 1),
            # P-core in group 0 (efficiency 1, must be sorted ahead of E-core)
            (0, rec_size, 1, 0x30, 0),
            # P-core in group 0 (efficiency 1)
            (0, rec_size, 1, 0xC0, 0),
        ]
        raw = bytearray()
        for rel, size, eff, mask, grp in records:
            item = actions_smoke._CoreRelationship()
            item.Relationship = rel
            item.Size = size
            item.EfficiencyClass = eff
            item.GroupCount = 1
            item.GroupMask[0].Mask = mask
            item.GroupMask[0].Group = grp
            raw.extend(bytes(item))
        payload = bytes(raw)

        def fake_glpie(rel, buf, length_ptr):
            if buf is None:
                length_ptr._obj.value = len(payload)
                C.set_last_error(122)
                return 0
            C.memmove(buf, payload, len(payload))
            length_ptr._obj.value = len(payload)
            return 1

        kernel = Mock()
        kernel.GetLogicalProcessorInformationEx.side_effect = fake_glpie
        with patch.object(actions_smoke, 'K', kernel):
            self.assertEqual(actions_smoke._physical_core_masks(0), [0x30, 0xC0, 0x3])
            self.assertEqual(actions_smoke._physical_core_masks(1), [0xC])


class PinnedLoadTest(unittest.TestCase):
    def _make_fake_kernel(self, app_mask, sys_mask, our_mask=None, set_results=None,
                          app_group=0, our_group=0, silent_override=False):
        our_mask = app_mask if our_mask is None else our_mask
        events = []
        masks = {999: our_mask}
        set_results = list(set_results) if set_results is not None else []
        kernel = Mock()
        kernel.GetCurrentProcess.return_value = 999
        kernel.OpenProcess.side_effect = lambda access, inherit, pid: 1000 + pid

        def close_handle(h):
            events.append(('close', h))
            return 1

        kernel.CloseHandle.side_effect = close_handle

        def get_aff(h, pm_ptr, sm_ptr):
            pm_ptr._obj.value = masks.get(h, app_mask)
            sm_ptr._obj.value = sys_mask
            return 1

        kernel.GetProcessAffinityMask.side_effect = get_aff

        def set_aff(h, mask):
            events.append(('set_aff', h, int(mask)))
            ok = set_results.pop(0) if set_results else 1
            if ok and not silent_override:
                masks[h] = int(mask)
            return ok

        kernel.SetProcessAffinityMask.side_effect = set_aff

        def proc_group(h):
            return our_group if h == 999 else app_group

        return kernel, proc_group, events

    def test_pins_app_and_burners_and_restores_after_burners_stop(self):
        app_proc = _fake_proc(42)
        burner_procs = [_fake_proc(101), _fake_proc(102)]
        kernel, proc_group, events = self._make_fake_kernel(0xFFFF, 0xFFFF)
        for p in burner_procs:
            p.kill.side_effect = lambda pid=p.pid: events.append(('kill', pid))
            p.wait.side_effect = lambda pid=p.pid: events.append(('wait', pid))

        with patch.object(actions_smoke, 'K', kernel), \
                patch.object(actions_smoke, '_process_group', side_effect=proc_group), \
                patch.object(actions_smoke, '_physical_core_masks', return_value=[0x3, 0xC, 0x30, 0xC0]), \
                patch.object(actions_smoke, 'burners', return_value=burner_procs) as mock_burners:
            with actions_smoke.pinned_load(app_proc) as pinned_mask:
                self.assertEqual(pinned_mask, 0x5)
                mock_burners.assert_called_once_with(2)
                self.assertIn(('set_aff', 1042, 0x5), events)
                self.assertIn(('set_aff', 1101, 0x5), events)
                self.assertIn(('set_aff', 1102, 0x5), events)

        kill_idx = max(i for i, e in enumerate(events) if e[0] == 'wait')
        restore_idx = events.index(('set_aff', 1042, 0xFFFF))
        self.assertLess(kill_idx, restore_idx)
        self.assertIn(('close', 1042), events)

    def test_restores_on_exception_inside_block(self):
        app_proc = _fake_proc(42)
        burner_procs = [_fake_proc(101), _fake_proc(102)]
        kernel, proc_group, events = self._make_fake_kernel(0xFFFF, 0xFFFF)
        with patch.object(actions_smoke, 'K', kernel), \
                patch.object(actions_smoke, '_process_group', side_effect=proc_group), \
                patch.object(actions_smoke, '_physical_core_masks', return_value=[0x3, 0xC]), \
                patch.object(actions_smoke, 'burners', return_value=burner_procs):
            with self.assertRaisesRegex(RuntimeError, 'boom'):
                with actions_smoke.pinned_load(app_proc):
                    raise RuntimeError('boom')
        self.assertIn(('set_aff', 1042, 0xFFFF), events)
        for p in burner_procs:
            p.kill.assert_called_once()
            p.wait.assert_called_once()

    def test_scales_burners_to_popcount_on_single_core_without_redundant_set(self):
        app_proc = _fake_proc(42)
        burner_procs = [_fake_proc(101)]
        kernel, proc_group, events = self._make_fake_kernel(0x1, 0x1, our_mask=0x1)
        with patch.object(actions_smoke, 'K', kernel), \
                patch.object(actions_smoke, '_process_group', side_effect=proc_group), \
                patch.object(actions_smoke, '_physical_core_masks', return_value=[0x1]), \
                patch.object(actions_smoke, 'burners', return_value=burner_procs) as mock_burners:
            with actions_smoke.pinned_load(app_proc) as pinned_mask:
                self.assertEqual(pinned_mask, 0x1)
                mock_burners.assert_called_once_with(1)
        self.assertFalse(any(e[0] == 'set_aff' for e in events))

    def test_graceful_fallback_when_job_object_denies_set_affinity(self):
        app_proc = _fake_proc(42)
        fallback_procs = [_fake_proc(200 + i) for i in range(4)]
        kernel, proc_group, events = self._make_fake_kernel(0x000F, 0xFFFF, set_results=[0])
        with patch.object(actions_smoke, 'K', kernel), \
                patch.object(actions_smoke, '_process_group', side_effect=proc_group), \
                patch.object(actions_smoke, '_physical_core_masks', return_value=[0x3, 0xC]), \
                patch.object(actions_smoke, 'burners', return_value=fallback_procs) as mock_burners:
            with actions_smoke.pinned_load(app_proc) as pinned_mask:
                self.assertEqual(pinned_mask, 0)
                mock_burners.assert_called_once_with(4)
        self.assertEqual([e for e in events if e[0] == 'set_aff'], [('set_aff', 1042, 0x5)])
        for p in fallback_procs:
            p.kill.assert_called_once()

    def test_graceful_fallback_when_job_object_silently_overrides_set_affinity(self):
        app_proc = _fake_proc(42)
        fallback_procs = [_fake_proc(200 + i) for i in range(4)]
        kernel, proc_group, events = self._make_fake_kernel(0x000F, 0xFFFF, silent_override=True)
        with patch.object(actions_smoke, 'K', kernel), \
                patch.object(actions_smoke, '_process_group', side_effect=proc_group), \
                patch.object(actions_smoke, '_physical_core_masks', return_value=[0x3, 0xC]), \
                patch.object(actions_smoke, 'burners', return_value=fallback_procs) as mock_burners:
            with actions_smoke.pinned_load(app_proc) as pinned_mask:
                self.assertEqual(pinned_mask, 0)
                mock_burners.assert_called_once_with(4)
        self.assertEqual([e for e in events if e[0] == 'set_aff'], [('set_aff', 1042, 0x5)])
        for p in fallback_procs:
            p.kill.assert_called_once()

    def test_graceful_fallback_when_burner_pin_fails(self):
        app_proc = _fake_proc(42)
        candidate = [_fake_proc(101), _fake_proc(102)]
        fallback = [_fake_proc(201), _fake_proc(202), _fake_proc(203), _fake_proc(204)]
        kernel, proc_group, events = self._make_fake_kernel(0x000F, 0xFFFF, set_results=[1, 1, 0, 1])
        with patch.object(actions_smoke, 'K', kernel), \
                patch.object(actions_smoke, '_process_group', side_effect=proc_group), \
                patch.object(actions_smoke, '_physical_core_masks', return_value=[0x3, 0xC]), \
                patch.object(actions_smoke, 'burners', side_effect=[candidate, fallback]) as mock_burners:
            with actions_smoke.pinned_load(app_proc) as pinned_mask:
                self.assertEqual(pinned_mask, 0)
                self.assertEqual([c.args[0] for c in mock_burners.call_args_list], [2, 4])
                self.assertIn(('set_aff', 1042, 0x000F), events)
        for p in candidate + fallback:
            p.kill.assert_called_once()
            p.wait.assert_called_once()

    def test_graceful_fallback_on_multigroup_gt64_proc_mask_zero(self):
        app_proc = _fake_proc(42)
        fallback = [_fake_proc(300 + i) for i in range(8)]
        kernel, proc_group, events = self._make_fake_kernel(0, 0, app_group=None, our_group=None)
        with patch.object(actions_smoke, 'K', kernel), \
                patch.object(actions_smoke, '_process_group', side_effect=proc_group), \
                patch.object(actions_smoke.os, 'cpu_count', return_value=8), \
                patch.object(actions_smoke, 'burners', return_value=fallback) as mock_burners:
            with actions_smoke.pinned_load(app_proc) as pinned_mask:
                self.assertEqual(pinned_mask, 0)
                mock_burners.assert_called_once_with(8)
        self.assertFalse(any(e[0] == 'set_aff' for e in events))

    def test_graceful_fallback_on_mismatched_processor_groups(self):
        app_proc = _fake_proc(42)
        fallback = [_fake_proc(300 + i) for i in range(4)]
        kernel, proc_group, events = self._make_fake_kernel(0x000F, 0x000F, app_group=1, our_group=0)
        with patch.object(actions_smoke, 'K', kernel), \
                patch.object(actions_smoke, '_process_group', side_effect=proc_group), \
                patch.object(actions_smoke, 'burners', return_value=fallback) as mock_burners:
            with actions_smoke.pinned_load(app_proc) as pinned_mask:
                self.assertEqual(pinned_mask, 0)
                mock_burners.assert_called_once_with(4)
        self.assertFalse(any(e[0] == 'set_aff' for e in events))

    def test_skips_restore_when_app_already_exited(self):
        app_proc = _fake_proc(42, poll_values=[1])
        burner_procs = [_fake_proc(101), _fake_proc(102)]
        kernel, proc_group, events = self._make_fake_kernel(0xFFFF, 0xFFFF)
        with patch.object(actions_smoke, 'K', kernel), \
                patch.object(actions_smoke, '_process_group', side_effect=proc_group), \
                patch.object(actions_smoke, '_physical_core_masks', return_value=[0x3, 0xC]), \
                patch.object(actions_smoke, 'burners', return_value=burner_procs):
            with actions_smoke.pinned_load(app_proc):
                pass
        self.assertNotIn(('set_aff', 1042, 0xFFFF), events)
        self.assertIn(('close', 1042), events)

    def test_live_win32_affinity_roundtrip_on_real_subprocesses(self):
        def query_mask(pid):
            h = actions_smoke.K.OpenProcess(actions_smoke.PROCESS_QUERY_INFORMATION, False, pid)
            self.assertTrue(h)
            try:
                pm, sm = C.c_size_t(0), C.c_size_t(0)
                self.assertTrue(actions_smoke.K.GetProcessAffinityMask(h, C.byref(pm), C.byref(sm)))
                return pm.value
            finally:
                actions_smoke.K.CloseHandle(h)

        sleeper_cmd = [sys.executable, '-c', 'import time; time.sleep(30)']
        target = subprocess.Popen(sleeper_cmd, creationflags=subprocess.CREATE_NO_WINDOW)
        fake_burners = []

        def spawn_sleepers(n):
            procs = [subprocess.Popen(sleeper_cmd, creationflags=subprocess.CREATE_NO_WINDOW) for _ in range(n)]
            fake_burners.extend(procs)
            return procs

        try:
            before = query_mask(target.pid)
            group = actions_smoke._process_group(actions_smoke.K.GetCurrentProcess())
            if group is not None and before:
                cores = actions_smoke._physical_core_masks(group)
                self.assertTrue(cores)
                expected = actions_smoke.select_affinity_mask(before, cores, max_cores=2)
                with patch.object(actions_smoke, 'burners', side_effect=spawn_sleepers):
                    with actions_smoke.pinned_load(target) as pinned:
                        if pinned:
                            self.assertEqual(pinned, expected)
                            self.assertEqual(query_mask(target.pid), expected)
                            self.assertEqual(len(fake_burners), expected.bit_count())
                            for p in fake_burners:
                                self.assertEqual(query_mask(p.pid), expected)
                self.assertEqual(query_mask(target.pid), before)
        finally:
            if target.poll() is None:
                target.kill()
            target.wait()

    def test_live_win32_job_object_affinity_limit_falls_back_gracefully(self):
        class JobLimits(C.Structure):
            _fields_ = [
                ('PerProcessUserTimeLimit', C.c_int64),
                ('PerJobUserTimeLimit', C.c_int64),
                ('LimitFlags', W.DWORD),
                ('MinimumWorkingSetSize', C.c_size_t),
                ('MaximumWorkingSetSize', C.c_size_t),
                ('ActiveProcessLimit', W.DWORD),
                ('Affinity', C.c_size_t),
                ('PriorityClass', W.DWORD),
                ('SchedulingClass', W.DWORD),
            ]

        k32 = C.WinDLL('kernel32', use_last_error=True)
        k32.CreateJobObjectW.argtypes = [C.c_void_p, W.LPCWSTR]
        k32.CreateJobObjectW.restype = W.HANDLE
        k32.SetInformationJobObject.argtypes = [W.HANDLE, C.c_int, C.c_void_p, W.DWORD]
        k32.SetInformationJobObject.restype = W.BOOL
        k32.AssignProcessToJobObject.argtypes = [W.HANDLE, W.HANDLE]
        k32.AssignProcessToJobObject.restype = W.BOOL
        k32.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
        k32.OpenProcess.restype = W.HANDLE
        k32.CloseHandle.argtypes = [W.HANDLE]

        me = actions_smoke.K.GetCurrentProcess()
        pm, sm = C.c_size_t(0), C.c_size_t(0)
        if not actions_smoke.K.GetProcessAffinityMask(me, C.byref(pm), C.byref(sm)):
            self.skipTest('Multi-group or unavailable affinity mask')
        allowed = pm.value & sm.value
        # Pick 3 available CPUs so select_affinity_mask (max 2) differs from the job's 3-CPU affinity limit.
        job_mask = 0
        rem = allowed
        while rem and job_mask.bit_count() < 3:
            bit = rem & -rem
            job_mask |= bit
            rem ^= bit
        if job_mask.bit_count() < 3:
            self.skipTest('Need at least 3 logical CPUs to test Job Object affinity rejection')

        job = k32.CreateJobObjectW(None, None)
        self.assertTrue(job)
        sleeper_cmd = [sys.executable, '-c', 'import time; time.sleep(30)']
        target = subprocess.Popen(sleeper_cmd, creationflags=subprocess.CREATE_NO_WINDOW)
        proc_h = None
        spawned_counts = []
        try:
            limits = JobLimits()
            limits.LimitFlags = 0x0010  # JOB_OBJECT_LIMIT_AFFINITY
            limits.Affinity = job_mask
            if not k32.SetInformationJobObject(job, 2, C.byref(limits), C.sizeof(limits)):
                self.skipTest('Job Object affinity limit configuration denied in this environment')
            proc_h = k32.OpenProcess(0x001F0FFF, False, target.pid)  # PROCESS_ALL_ACCESS
            self.assertTrue(proc_h)
            if not k32.AssignProcessToJobObject(job, proc_h):
                self.skipTest('Nested job assignment denied in this environment')

            def fake_burners(n):
                spawned_counts.append(n)
                return [_fake_proc(500 + i) for i in range(n)]

            with patch.object(actions_smoke, 'burners', side_effect=fake_burners):
                with actions_smoke.pinned_load(target) as pinned:
                    self.assertEqual(pinned, 0)
            self.assertEqual(spawned_counts, [3])
        finally:
            if proc_h:
                k32.CloseHandle(proc_h)
            if target.poll() is None:
                target.kill()
            target.wait()
            k32.CloseHandle(job)


if __name__ == '__main__':
    unittest.main()
