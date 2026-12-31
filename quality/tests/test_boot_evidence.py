# SPDX-License-Identifier: MIT
import importlib.util,pathlib,tempfile,unittest
P=pathlib.Path(__file__).parents[2]; spec=importlib.util.spec_from_file_location('e',P/'tools/testing/check_boot_evidence.py');e=importlib.util.module_from_spec(spec);spec.loader.exec_module(e)

FULL = """# SPDX-License-Identifier: MIT
[BH-DIAG] BOOT_STAGE stage=BOOT_KERNEL_ENTRY status=SUCCEEDED timestamp_ns=1
[BH-DIAG] BOOT_STAGE stage=BOOT_PLATFORM_READY status=SUCCEEDED timestamp_ns=2
[BH-DIAG] BOOT_STAGE stage=BOOT_MEMORY_READY status=SUCCEEDED timestamp_ns=3
[BH-DIAG] BOOT_STAGE stage=BOOT_SCHEDULER_READY status=SUCCEEDED timestamp_ns=4
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_MODULE_FOUND status=SUCCEEDED timestamp_ns=5
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_ELF_VALIDATED status=SUCCEEDED timestamp_ns=6
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_SEGMENTS_MAPPED status=SUCCEEDED timestamp_ns=7
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_STACK_READY status=SUCCEEDED timestamp_ns=8
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_THREAD_CREATED status=SUCCEEDED timestamp_ns=9
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_THREAD_ENQUEUED status=SUCCEEDED timestamp_ns=10
[BH-DIAG] BOOT_STAGE stage=BOOT_USER_ENTRY_PREPARED status=SUCCEEDED timestamp_ns=11
[BH-DIAG] BOOT_STAGE stage=BOOT_USER_ENTRY_ATTEMPTED status=SUCCEEDED timestamp_ns=12
[BH-DIAG] BOOT_STAGE stage=BOOT_USERSPACE_REACHED status=SUCCEEDED timestamp_ns=13
[BH-DIAG] BOOT_STAGE stage=BOOT_SERVICE_HANDOFF status=SUCCEEDED timestamp_ns=14
[BH-DIAG] BOOT_STAGE stage=BOOT_COMPLETE status=SUCCEEDED timestamp_ns=15
"""

class EvidenceTests(unittest.TestCase):
 def check(self,name,code,result):
  report,got=e.parse(P/'quality/fixtures/diag'/name,'x86_64','desktop_headless');self.assertEqual((got,report['result']),(code,result))
 def parse_text(self,text,**kw):
  with tempfile.TemporaryDirectory() as tmp:
   path=pathlib.Path(tmp)/'boot.log'; path.write_text(text,encoding='utf-8')
   return e.parse(path,'x86_64','desktop_headless',**kw)
 def test_success(self):self.check('successful_x86_64_boot.log',0,'succeeded')
 def test_failure(self):self.check('userspace_entry_failure.log',1,'failed')
 def test_missing(self):self.check('missing_stage.log',3,'incomplete')
 def test_duplicate(self):self.check('duplicate_stage.log',2,'malformed')
 def test_malformed(self):self.check('malformed_event.log',2,'malformed')
 def test_panic_after_complete_is_not_success(self):
  report,code=self.parse_text(FULL+'PANIC: Translation fault after boot\n')
  self.assertEqual(code,1); self.assertEqual(report['boot_outcome'],'succeeded')
  self.assertEqual(report['runtime_outcome'],'failed'); self.assertEqual(report['failure_category'],'PANIC')
 def test_structured_panic_after_complete_is_not_success(self):
  report,code=self.parse_text(FULL+'================ KERNEL PANIC ================\nmessage : boom\n')
  self.assertEqual(code,1); self.assertEqual(report['result'],'failed'); self.assertEqual(report['runtime_outcome'],'failed')
 def test_failed_stage_followed_by_complete_is_failure(self):
  text=FULL.replace('stage=BOOT_SCHEDULER_READY status=SUCCEEDED','stage=BOOT_SCHEDULER_READY status=FAILED')
  report,code=self.parse_text(text)
  self.assertEqual(code,1); self.assertEqual(report['result'],'failed'); self.assertEqual(report['first_failed_stage'],'BOOT_SCHEDULER_READY')
 def test_missing_mandatory_intermediate_stage_is_incomplete(self):
  text='\n'.join(l for l in FULL.splitlines() if 'BOOT_MEMORY_READY' not in l)+'\n'
  report,code=self.parse_text(text)
  self.assertEqual(code,3); self.assertEqual(report['result'],'incomplete'); self.assertIn('BOOT_MEMORY_READY',report['missing_mandatory_stages'])
 def test_truncated_log_appears_successful_is_rejected(self):
  text='\n'.join(l for l in FULL.splitlines() if 'BOOT_SERVICE_HANDOFF' not in l).rstrip('\n')
  report,code=self.parse_text(text)
  self.assertNotEqual(report['result'],'succeeded'); self.assertIn(code,(2,3))
 def test_truncated_last_marker_is_malformed(self):
  report,code=self.parse_text(FULL+'[BH-DIAG] BOOT_STA')
  self.assertEqual(code,2); self.assertEqual(report['result'],'malformed')
 def test_out_of_order_marker_is_malformed(self):
  lines=FULL.splitlines(); lines[3],lines[4]=lines[4],lines[3]
  report,code=self.parse_text('\n'.join(lines)+'\n')
  self.assertEqual(code,2); self.assertEqual(report['result'],'malformed')
 def test_optional_stage_override_does_not_make_all_stages_mandatory(self):
  text='\n'.join(l for l in FULL.splitlines() if 'BOOT_INIT_' not in l)+'\n'
  report,code=self.parse_text(text,required_stages=['BOOT_KERNEL_ENTRY','BOOT_COMPLETE'])
  self.assertEqual(code,0); self.assertEqual(report['result'],'succeeded')
 def test_unknown_future_stage_is_warning_not_success(self):
  text=FULL+'[BH-DIAG] BOOT_STAGE stage=BOOT_FUTURE status=SUCCEEDED\n'
  report,code=self.parse_text(text)
  self.assertEqual(code,0); self.assertTrue(any('unknown future stage' in w for w in report['warnings']))
if __name__=='__main__':unittest.main()
