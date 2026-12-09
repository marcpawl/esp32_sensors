interview me.  

Goal:  We want to post the chip temperature to to spreadsheet.  Let's create the plan for implementing thermo::logic::build_json, and thermo::logic::Application::try_post_measurements and thermo::logic::Application::post_measurements.

Posting of measurements should take 5 attempts with a backoff time starting at 5 seconds, and then doubling every attempt.

A failed posting will drop the data.

In the first bucket fix:
cd /project/mcgowan/build_esp32s3 && /opt/esp/python_env/idf6.1_py3.12_env/bin/python /opt/esp/idf/components/partition_table/check_sizes.py --offset 0x8000 partition --type app /project/mcgowan/build_esp32s3/partition_table/partition-table.bin /project/mcgowan/build_esp32s3/mcgowan.bin
Error: app partition is too small for binary mcgowan.bin size 0x13de70:
  - Part 'factory' 0/0 @ 0x10000 size 0x100000 (overflow 0x3de70)


Outside of the scope of this plan is the removal of thermo::logic::payload , which will be removed in the near future.

Update this file with the plan.
