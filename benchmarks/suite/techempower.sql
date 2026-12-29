-- The tables of techempower.md at the start of each run, beside the shop's. The numbers come from a
-- formula, so that they are the same everywhere.

insert into world select n, 1 + (n * 7919) % 10000 from generate_series(1, 10000) n order by n;
insert into cachedworld select n, 1 + (n * 6101) % 10000 from generate_series(1, 10000) n order by n;

-- The dozen of TechEmpower's rules, whose example has them all.
insert into fortune values
(1, 'fortune: No such file or directory'),
(2, 'A computer scientist is someone who fixes things that aren''t broken.'),
(3, 'After enough decimal places, nobody gives a damn.'),
(4, 'A bad random number generator: 1, 1, 1, 1, 1, 4.33e+67, 1, 1, 1'),
(5, 'A computer program does what you tell it to do, not what you want it to do.'),
(6, 'Emacs is a nice operating system, but I prefer UNIX. — Tom Christaensen'),
(7, 'Any program that runs right is obsolete.'),
(8, 'A list is only as strong as its weakest link. — Donald Knuth'),
(9, 'Feature: A bug with seniority.'),
(10, 'Computers make very fast, very accurate mistakes.'),
(11, '<script>alert("This should not be displayed in a browser alert box.");</script>'),
(12, 'フレームワークのベンチマーク');
