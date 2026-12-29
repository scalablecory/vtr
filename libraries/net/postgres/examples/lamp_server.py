"""A real PostgreSQL 16 with the tables of the lamp shop, for the examples: the benchmark suite's
(benchmarks/suite/database.py), on 127.0.0.1. Where it is not there, the example is skipped."""
import contextlib
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '../../../../benchmarks/suite'))

TABLES = """
set role shop;
create table lamps (id bigint primary key, name text not null, euros integer not null,
                    stock integer not null);
create table bills (id bigint generated always as identity primary key,
                    lamp bigint not null references lamps, pieces integer not null, customer text);
insert into lamps values (1, 'desk lamp', 35, 5), (2, 'floor lamp', 120, 2),
                         (3, 'night light', 9, 0);
create view slow_count_of_visitors as select 214::bigint as visitors from pg_sleep(20);
"""


@contextlib.contextmanager
def lamp_server():
    """Gives the port."""
    try:
        import database
        both = database.Databases()
    except (ImportError, OSError) as why:
        print('SKIP: %s' % why, flush=True)
        sys.exit(77)
    except database.Missing as why:
        print('SKIP: %s' % why, flush=True)
        sys.exit(77)
    try:
        both.start()
        both.sql(TABLES)
        yield both
    except database.Missing as why:
        print('SKIP: %s' % why, flush=True)
        sys.exit(77)
    finally:
        both.stop()


def run(both, *words, password='shop', note=None):
    """Runs the example (this script's arguments) and shows it as a person would type it."""
    name = os.path.basename(sys.argv[1])
    print('$', name, 'shop@localhost/shop', *words, *(['  #', note] if note else []), flush=True)
    subprocess.run([*sys.argv[1:], 'shop@127.0.0.1:%d/shop' % both.postgres, *words], check=False,
                   timeout=60, stderr=subprocess.STDOUT,
                   env={**os.environ, 'LAMP_SHOP_PASSWORD': password})
