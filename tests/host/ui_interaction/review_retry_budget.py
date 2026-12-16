"""Fixed retry-budget contract (adapts the review kit's bug demo).

The kit's original probe returned success when ten same-timestamp ticks were
all granted (the defect: failed publishes reset the budget). After the WF22
retry repair, failed attempts must not replenish anything, an explicit
trigger resets the budget, and success disarms. This asserts the FIXED
behavior through the real flag/budget functions, including the failure
callback on every attempt — not bare tick_due calls. No device, SDK or media.
"""
from pathlib import Path
import argparse, subprocess, tempfile
p=argparse.ArgumentParser()
p.add_argument('--repo',type=Path,required=True)
a=p.parse_args();repo=a.repo.resolve();here=repo/'tests/host/ui_interaction'
flags=['-std=c++17','-O1','-ffunction-sections','-fdata-sections',
       '-DLV_CONF_SKIP','-DLV_KCONFIG_IGNORE',
       '-I'+str(repo/'main'),'-I'+str(here/'stubs'),
       '-I'+str(repo/'components'),'-I'+str(repo/'components/lvgl/include'),
       '-I'+str(repo/'components/lvgl/include/lvgl')]
with tempfile.TemporaryDirectory(prefix='chillog-review-retry-') as d:
    out=Path(d)/'retry'
    subprocess.run(['g++',*flags,str(here/'review_retry_budget.cpp'),
                    str(repo/'main/catalog_publish.cpp'),'-Wl,--gc-sections',
                    '-o',str(out)],check=True)
    subprocess.run([str(out)],check=True)
print('REVIEW_RETRY_FIXED_PASS')
