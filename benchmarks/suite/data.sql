-- The shop's data at the start of each run (contract.md, "The data at the start"), all of it from
-- formulas. database.py runs this once, in the schema of the contract, and copies the result.

-- password-0 to password-9, as contract.md's "Passwords" has them. Made with
-- crypto::keep_password from a seeded source, so the salts are as public as the passwords.
create temporary table password_lines (n int primary key, line text not null);
insert into password_lines values
(0, '$argon2id$v=19$m=19456,t=2,p=1$grWmzObzd75cDFBQXAvdDg$GheHjiqOivm3FLR2DHioc89/D15zpCr+eY/rc5xloCY'),
(1, '$argon2id$v=19$m=19456,t=2,p=1$42VWYRmDTNAhog4B5gVeoA$SYlsnAllCa2EqLTaFvURpzvuyqiAXNjwo8GsDd7P0J0'),
(2, '$argon2id$v=19$m=19456,t=2,p=1$UmUN/r+m9+7L8ZYWIA5CVQ$WfWhTFFkj7xpHL7fLlCn8XFDzLeX/ZawNMauwoaB5zE'),
(3, '$argon2id$v=19$m=19456,t=2,p=1$p5KANwU3qA5FYSkJ2AlhbA$SUSxCuo+7XFwXbTwQ8zpajcP8k3HaXi1Ng6Lxs/S9Uk'),
(4, '$argon2id$v=19$m=19456,t=2,p=1$40ucmWZ0o6914v2bm4TPDg$v4iIHqsuO2eol5AzeeM78DIlgUrG89j6Ux7YeSMnO00'),
(5, '$argon2id$v=19$m=19456,t=2,p=1$FbBb3E9raHRwm99VNzyuRw$Iilq8LAtPXdIizXkTMkOOn3IOlNBNfq5vUHDYq0hZbQ'),
(6, '$argon2id$v=19$m=19456,t=2,p=1$LRcAHOS9xPJ+/v77KvTSHQ$2Rpx30ISyXgKiEBHFDaFPa6xenUk1jzDMuODf24sv6Y'),
(7, '$argon2id$v=19$m=19456,t=2,p=1$mQICwdLPGYWMoEyXUiolVw$uiWaVgpgMKYipvTeyPel1StViHg8KoTW7DFAamnWSOA'),
(8, '$argon2id$v=19$m=19456,t=2,p=1$sxobUBGsZfWpXD/6e9LZ6g$zSNMSBR+hpkwFGHongmyoVhYjPqfTrRWOuXQWd8OhHc'),
(9, '$argon2id$v=19$m=19456,t=2,p=1$7fXuiJe/QovDdgtsPsdf+A$JXJzmRObMzDuAsCKRM3ui7/5XmAwJY21VPfYcjJz+Q8');

insert into customers (email, name, password_line)
select 'customer' || i || '@shop.test',
       case when i % 10 = 0 then 'Zoë O''Neil ' else 'Customer ' end || i,
       line
  from generate_series(1, 10000) i join password_lines p on p.n = i % 10
 order by i;

-- Some names have what JSON has to escape, and what it has not.
insert into products (category, name, description, price_cents, stock)
select 1 + (n - 1) % 20,
       case n % 10 when 0 then 'Café table '
                   when 1 then '24" monitor '
                   when 2 then 'Salt & pepper <set> '
                   when 3 then 'Tea \ coffee tin '
                   when 4 then 'Oil +5 °C 漆 '
                   else 'Product ' end || n,
       left(repeat('Product ' || n || ' is made of plain words, and it''s "sturdy". ', 20), 400),
       100 + (n::bigint * 7919 % 99900)::int,
       case when n = 10000 then 0 else 1000000000 end
  from generate_series(1, 10000) n
 order by n;

insert into orders (customer_id, placed_at, total_cents)
select 1 + (n - 1) % 10000, timestamptz '2026-01-01 00:00:00Z' + n * interval '10 seconds', 0
  from generate_series(1, 200000) n
 order by n;
insert into order_lines (order_id, product_id, quantity, price_cents)
select o.id, p.id, 1 + (o.id + k) % 3, p.price_cents
  from orders o cross join generate_series(0, 2) k
  join products p on p.id = 1 + (o.id * 3 + k * 37) % 9999
 order by o.id, p.id;
update orders o set total_cents = s.total
  from (select order_id, sum(quantity::bigint * price_cents) as total
          from order_lines group by order_id) s
 where s.order_id = o.id;

-- A token is the base64url of the SHA-256 of its words, and its row the SHA-256 of the token.
-- They outlast each copy of this database.
insert into sessions (token_hash, customer_id, expires_at)
select sha256(convert_to(translate(rtrim(encode(sha256(convert_to(words, 'UTF8')), 'base64'), '='),
                                   '+/', '-_'), 'UTF8')),
       customer, timestamptz '2100-01-01 00:00:00Z'
  from (select 'bench-session-' || n as words, n as customer from generate_series(1, 10000) n
        union all
        select 'bench-cold-' || n, 1 + (n - 1) % 10000 from generate_series(1, 200000) n) s;
