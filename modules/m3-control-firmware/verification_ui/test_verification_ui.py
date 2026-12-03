"""Small dependency-free tests for new UI evidence and command bridge (not M3 tests)."""
import json, tempfile, unittest
from pathlib import Path
from parameters import Bridge, validate
from verification import checks, extract_json, evidence_rows, SAFETY_COUNTS, write_summary

class FakeOperator:
    def __init__(self): self.next_id=1;self.acks=[]
    def step(self,now): return []
    def command(self,now,cmd,**fields):
        rid=self.next_id;self.next_id+=1
        return json.dumps(dict(request_id=rid,cmd=cmd,**fields)).encode()
    def receive(self,now,datagrams): self.acks.extend(json.loads(x) for x in datagrams)

class Tests(unittest.TestCase):
    def test_no_false_pass(self):
        self.assertEqual(checks('camera_loss',{})[0]['result'],'NOT RUN')
        self.assertEqual(checks('fan_state_lost',{'off_after_loss_ms':100.1})[0]['result'],'FAIL')
        self.assertEqual(checks('step',{'overshoot_mm':50})[0]['result'],'FAIL')
    def test_safety_coverage(self):
        self.assertEqual(sum(SAFETY_COUNTS.values()),110)
        r={'mode':'virtual','off_after_loss_ms':195,'last_real_to_disable_ms':201}
        by={c['metric']:c['result'] for c in checks('repeated_frame',r)}
        self.assertEqual(by['last_real_to_disable_ms'],'FAIL')
        self.assertEqual(by['disabled_command_zero'],'NOT RUN')
        self.assertEqual({c['metric']:c['result'] for c in checks('m2_restart',{'session_restarted':False})}['session_restarted'],'FAIL')
    def test_no_virtual_r33(self):
        self.assertEqual(checks('r33_latency',{'mode':'virtual','board_diag':{'lat_max_us':0}}),[])
    def test_json(self):
        self.assertEqual(extract_json('log\n{"scenario":"hold"}\n')['scenario'],'hold')
    def test_readonly_and_ack(self):
        with tempfile.TemporaryDirectory() as d:
            b=Bridge(Path(d)/'events.log');op=b.attach(FakeOperator)();b.requests.put(('kp',1.4))
            m=json.loads(op.step(1)[0]);self.assertEqual(m['param'],'kp');self.assertEqual(m['value'],1.4)
            op.receive(1.01,[json.dumps(dict(request_id=m['request_id'],cmd='set',param='kp',ok=True,applied=1.4,reason='ok')).encode()])
            self.assertEqual(b.events.get()['kind'],'sent');self.assertTrue(b.events.get()['ok'])
            b.requests.put(('abs_max_rpm',6000));m=json.loads(op.step(2)[0]);op.receive(2.01,[json.dumps(dict(request_id=m['request_id'],cmd='set',param='abs_max_rpm',ok=False,applied=6000,reason='read_only')).encode()]);b.events.get();self.assertFalse(b.events.get()['ok'])
            self.assertEqual(len(b.path.read_text().splitlines()),4)
    def test_validate(self):
        self.assertEqual(validate('kp','999'),999)
        with self.assertRaises(ValueError):validate('kp','nan')
    def test_dataset(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/'sample.json';p.write_text(json.dumps({'camera_loss':{'off_after_loss_ms':190,'in_fault_until_reset':True}}));self.assertEqual(evidence_rows(p)[0][1]['result'],'PASS')

if __name__=='__main__': unittest.main()
