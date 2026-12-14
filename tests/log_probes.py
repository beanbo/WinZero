import importlib.util
import tempfile
import unittest
from pathlib import Path


def load(name):
    file=Path(__file__).resolve().parents[1]/"bench"/(name+".py")
    spec=importlib.util.spec_from_file_location(name,file)
    module=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class Probes(unittest.TestCase):
    def test_bad_evidence(self):
        logs=load("logdata")
        bench=load("logrun")
        with tempfile.TemporaryDirectory() as td:
            a=logs.build(Path(td)/"test",1000)
            b=logs.build(Path(td)/"repeat",1000)
            self.assertEqual(a,b)
            info=a['files']['million.log']
            row=dict(ok=True,id="proof",first=info['first'][0],scrolled=info['first'][2],last=info['last'],
                     rows=1000,match=17,matches=1,controls_ms=27,all_matches_ms=68,shell_ms=12,line_ms=25,index_ms=60,scroll_ms=28,search_ms=61)
            bench.check(row,"proof",info)
            for k,v in [('id','stale'),('first','other'),('scrolled',row['first']),('last','bad'),
                        ('rows',999),('match',18),('matches',0),('line_ms',0),('scroll_ms',20),('ok',False)]:
                with self.subTest(field=k),self.assertRaises(ValueError):
                    bench.check(dict(row,**{k:v}),"proof",info)


if __name__=="__main__":
    unittest.main()
