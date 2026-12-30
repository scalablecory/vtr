//! The contract's statements. Those that read share connections, on which tokio-postgres sends
//! them behind each other without waiting; one that writes has a connection of its own.

use std::{
    error::Error,
    net::SocketAddr,
    ops::Deref,
    pin::pin,
    sync::{
        Arc,
        atomic::{AtomicU64, AtomicUsize, Ordering::Relaxed},
    },
    task::Poll,
    time::{Duration, Instant},
};

use arc_swap::ArcSwapOption;
use chrono::{DateTime, Utc};
use deadpool::managed::QueueMode;
use deadpool_postgres::{
    Hook, HookError, Manager, ManagerConfig, Object as Lent, Pool, RecyclingMethod, Runtime,
};
use futures::{future::try_join_all, poll};
use tokio::{task::JoinHandle, time::sleep, try_join};
use tokio_postgres::{Client, Config, NoTls, Row, Statement, types::ToSql};

use crate::{error::Failure, models::*, sessions::Session, techempower};

const PAGE_SIZE: usize = 20;
const CONNECT_PATIENCE: Duration = Duration::from_secs(15);

const LOCK: &str = "select id from products where id = any($1::bigint[]) order by id for update";
const TAKE: &str = "
update products p set stock = p.stock - w.quantity
  from unnest($1::bigint[], $2::int[]) as w(product_id, quantity)
 where p.id = w.product_id and p.stock >= w.quantity
 returning p.id, p.name, p.price_cents";
const PLACE: &str = "
with placed as (
  insert into orders (customer_id, total_cents) values ($1, $2) returning id, placed_at
), kept as (
  insert into order_lines (order_id, product_id, quantity, price_cents)
  select placed.id, l.* from placed, unnest($3::bigint[], $4::int[], $5::int[]) as l
)
select id, placed_at from placed";
const SIGN_IN: &str =
    "insert into sessions (token_hash, customer_id, expires_at) values ($1, $2, $3)";
const SIGN_OUT: &str = "delete from sessions where token_hash = $1";
/// Prepared on each connection for who writes, as soon as it is there.
const WRITES: [&str; 6] = [LOCK, TAKE, PLACE, SIGN_IN, SIGN_OUT, techempower::RENEW];

type Value<'a> = &'a (dyn ToSql + Sync);

pub struct Account {
    pub id: i64,
    pub name: String,
    pub password_line: String,
}

/// A connection for statements that read, all of which are prepared on it.
pub struct Shared {
    pub client: Client,
    pub techempower: techempower::Statements,
    customer: Statement,
    session: Statement,
    products: Statement,
    product: Statement,
    orders: Statement,
    order: Statement,
    owed: AtomicUsize,
}

/// Empty while there is no connection.
type Place = ArcSwapOption<Shared>;

pub struct Store {
    shared: Vec<Arc<Place>>,
    next: AtomicUsize,
    lent: Pool,
    behind: AtomicU64,
    waited: AtomicU64,
    waited_ns: AtomicU64,
}

impl Store {
    /// Fails when PostgreSQL is not there. `shared` connections are for reading. `lent` ones are
    /// for what is written: PostgreSQL answers that when the disk has it, and all that was sent
    /// behind it on the same connection would wait too.
    pub async fn new(
        address: SocketAddr,
        shared: usize,
        lent: usize,
    ) -> Result<Self, Box<dyn Error>> {
        let mut config = Config::new();
        config
            .host(address.ip().to_string())
            .port(address.port())
            .user("shop")
            .password("shop")
            .dbname("shop")
            .connect_timeout(CONNECT_PATIENCE);

        let connected = try_join_all((0..shared).map(|_| connect(&config))).await?;
        let shared = connected
            .into_iter()
            .map(|(shared, connection)| {
                let place = Arc::new(Place::from_pointee(shared));
                tokio::spawn(keep_connected(
                    config.clone(),
                    Arc::clone(&place),
                    connection,
                ));
                place
            })
            .collect();
        // Whether a connection still stands is seen without asking the server.
        let manager = Manager::from_config(
            config,
            NoTls,
            ManagerConfig {
                recycling_method: RecyclingMethod::Fast,
            },
        );
        let lent = Pool::builder(manager)
            .max_size(lent)
            .queue_mode(QueueMode::Lifo)
            .post_create(Hook::async_fn(|client, _| {
                Box::pin(async {
                    try_join_all(WRITES.map(|statement| client.prepare_cached(statement)))
                        .await
                        .map_err(HookError::Backend)?;
                    Ok(())
                })
            }))
            .wait_timeout(Some(CONNECT_PATIENCE))
            .runtime(Runtime::Tokio1)
            .build()?;
        Ok(Self {
            shared,
            next: AtomicUsize::new(0),
            lent,
            behind: AtomicU64::new(0),
            waited: AtomicU64::new(0),
            waited_ns: AtomicU64::new(0),
        })
    }

    pub fn counters(&self) -> ClientCounters {
        let shared = self
            .shared
            .iter()
            .filter(|place| place.load().is_some())
            .count();
        ClientCounters {
            open: shared + self.lent.status().size,
            behind: self.behind.load(Relaxed),
            waited: self.waited.load(Relaxed),
            waited_ns: self.waited_ns.load(Relaxed),
        }
    }

    pub async fn account(&self, email: &str) -> Result<Option<Account>, Failure> {
        let on = self.shared()?;
        let row = on.client.query_opt(&on.customer, &[&email]).await;
        on.answered();
        Ok(row?.map(|row| Account {
            id: row.get(0),
            name: row.get(1),
            password_line: row.get(2),
        }))
    }

    pub async fn session(&self, token_hash: &[u8]) -> Result<Option<Session>, Failure> {
        let on = self.shared()?;
        let row = on.client.query_opt(&on.session, &[&token_hash]).await;
        on.answered();
        Ok(row?.map(|row| Session {
            customer: Customer {
                id: row.get(0),
                email: row.get(1),
                name: row.get(2),
            },
            expires: row.get(3),
        }))
    }

    pub async fn products(&self, category: i32, after: i64) -> Result<ProductPage, Failure> {
        let on = self.shared()?;
        let rows = on.client.query(&on.products, &[&category, &after]).await;
        on.answered();
        let products: Vec<_> = rows?
            .iter()
            .map(|row| ProductSummary {
                id: row.get(0),
                name: row.get(1),
                price_cents: row.get(2),
                stock: row.get(3),
            })
            .collect();
        let next = products
            .last()
            .filter(|_| products.len() == PAGE_SIZE)
            .map(|last| last.id);
        Ok(ProductPage { products, next })
    }

    pub async fn product(&self, id: i64) -> Result<Option<Product>, Failure> {
        let on = self.shared()?;
        let row = on.client.query_opt(&on.product, &[&id]).await;
        on.answered();
        Ok(row?.map(|row| Product {
            id: row.get(0),
            name: row.get(1),
            description: row.get(2),
            price_cents: row.get(3),
            stock: row.get(4),
        }))
    }

    pub async fn orders(&self, customer: i64) -> Result<OrderList, Failure> {
        let on = self.shared()?;
        let rows = on.client.query(&on.orders, &[&customer]).await;
        on.answered();
        let order = |row: &Row| OrderSummary {
            id: row.get(0),
            placed_at: row.get(1),
            total_cents: row.get(2),
        };
        Ok(OrderList {
            orders: rows?.iter().map(order).collect(),
        })
    }

    pub async fn order(&self, id: i64, customer: i64) -> Result<Option<Order>, Failure> {
        let on = self.shared()?;
        let rows = on.client.query(&on.order, &[&id, &customer]).await;
        on.answered();
        let rows = rows?;
        Ok(rows.first().map(|first| Order {
            id: first.get(0),
            placed_at: first.get(1),
            total_cents: first.get(2),
            lines: rows
                .iter()
                .map(|row| OrderLine {
                    product_id: row.get(3),
                    name: row.get(4),
                    quantity: row.get(5),
                    price_cents: row.get(6),
                })
                .collect(),
        }))
    }

    /// None when a product is not there or has too little stock.
    pub async fn place_order(
        &self,
        customer: i64,
        wanted: &[Object<OrderLineRequest>],
    ) -> Result<Option<Order>, Failure> {
        let mut wanted: Vec<(i64, i32)> = wanted
            .iter()
            .map(|Object(line)| (line.product_id.get(), line.quantity.get() as i32))
            .collect();
        wanted.sort_unstable();
        let (ids, quantities): (Vec<_>, Vec<_>) = wanted.into_iter().unzip();

        let lent = self.lend().await?;
        to_its_end(transact(lent, customer, ids, quantities)).await
    }

    /// A connection for one statement, each in turn.
    pub fn shared(&self) -> Result<InUse, Failure> {
        let first = self.next.fetch_add(1, Relaxed);
        let connected = (0..self.shared.len())
            .find_map(|n| self.shared[(first.wrapping_add(n)) % self.shared.len()].load_full())
            .ok_or(Failure::Busy)?;
        if connected.owed.fetch_add(1, Relaxed) > 0 {
            self.behind.fetch_add(1, Relaxed);
        }
        Ok(InUse(Some(connected)))
    }

    /// A connection for who writes, which goes back when it is dropped. For [`to_its_end`], and
    /// taken before that: a client who goes while it waits here waits no longer.
    pub async fn lend(&self) -> Result<Lent, Failure> {
        let mut lent = pin!(self.lent.get());
        if let Poll::Ready(lent) = poll!(lent.as_mut()) {
            return Ok(lent?);
        }
        let since = Instant::now();
        let lent = lent.await;
        self.waited.fetch_add(1, Relaxed);
        self.waited_ns
            .fetch_add(since.elapsed().as_nanos() as u64, Relaxed);
        Ok(lent?)
    }
}

/// Work that writes, in a task of its own, which goes on when the request's client has gone.
/// PostgreSQL would go on with the statement anyway. Its connection, back in the pool before the
/// answer, would let the next one who writes wait behind it; closed, it would let the pool open
/// another beside it, above the limit.
pub async fn to_its_end<T: Send + 'static>(work: impl Future<Output = T> + Send + 'static) -> T {
    tokio::spawn(work).await.expect("what writes does not panic")
}

pub async fn sign_in(
    lent: Lent,
    token_hash: &[u8],
    customer: i64,
    expires: DateTime<Utc>,
) -> Result<(), Failure> {
    write(lent, SIGN_IN, &[&token_hash, &customer, &expires]).await
}

pub async fn sign_out(lent: Lent, token_hash: &[u8]) -> Result<(), Failure> {
    write(lent, SIGN_OUT, &[&token_hash]).await
}

/// One statement that is a transaction by itself.
pub async fn write(
    lent: Lent,
    statement: &str,
    values: &[&(dyn ToSql + Sync)],
) -> Result<(), Failure> {
    let statement = lent.prepare_cached(statement).await?;
    lent.execute(&statement, values).await?;
    Ok(())
}

/// An order, whose ids are sorted.
async fn transact(
    lent: Lent,
    customer: i64,
    ids: Vec<i64>,
    quantities: Vec<i32>,
) -> Result<Option<Order>, Failure> {
    let (lock, take, place) = try_join!(
        lent.prepare_cached(LOCK),
        lent.prepare_cached(TAKE),
        lent.prepare_cached(PLACE)
    )?;
    // What is polled together goes out together, in this order: two round trips for the whole
    // transaction. The client's own `transaction()` waits for `begin` and for `commit` alone.
    let on = InTransaction(Some(lent));
    // Locked in the order of the ids, so that two orders never wait for each other.
    let to_lock: [Value; 1] = [&ids];
    let to_take: [Value; 2] = [&ids, &quantities];
    let ((), _, mut taken) = try_join!(
        biased;
        on.batch_execute("begin"),
        on.query(&lock, &to_lock),
        on.query(&take, &to_take),
    )?;
    if taken.len() < ids.len() {
        on.batch_execute("rollback").await?;
        on.ended();
        return Ok(None);
    }

    taken.sort_unstable_by_key(|row| row.get::<_, i64>(0));
    let lines: Vec<_> = taken
        .iter()
        .zip(&quantities)
        .map(|(row, &quantity)| OrderLine {
            product_id: row.get(0),
            name: row.get(1),
            quantity,
            price_cents: row.get(2),
        })
        .collect();
    let prices: Vec<_> = lines.iter().map(|line| line.price_cents).collect();
    let total_cents: i64 = lines
        .iter()
        .map(|line| i64::from(line.price_cents) * i64::from(line.quantity))
        .sum();
    // When the insert fails, the commit behind it rolls back.
    let to_place: [Value; 5] = [&customer, &total_cents, &ids, &quantities, &prices];
    let (placed, ()) = try_join!(
        biased;
        on.query_one(&place, &to_place),
        on.batch_execute("commit"),
    )?;
    on.ended();
    Ok(Some(Order {
        id: placed.get(0),
        placed_at: placed.get(1),
        total_cents,
        lines,
    }))
}

/// A shared connection while it owes an answer.
pub struct InUse(Option<Arc<Shared>>);

impl InUse {
    pub fn answered(mut self) {
        if let Some(shared) = self.0.take() {
            shared.owed.fetch_sub(1, Relaxed);
        }
    }
}

impl Deref for InUse {
    type Target = Shared;

    fn deref(&self) -> &Shared {
        self.0.as_ref().expect("it is there until the answer")
    }
}

/// The request's client has gone, and PostgreSQL still owes the answer.
impl Drop for InUse {
    fn drop(&mut self) {
        if let Some(shared) = self.0.take() {
            tokio::spawn(async move {
                // No statement: it is answered after all that was sent before it.
                let _ = shared.client.check_connection().await;
                shared.owed.fetch_sub(1, Relaxed);
            });
        }
    }
}

/// A lent connection from `begin` to the end of the transaction. When a failure drops it before
/// that, it is closed, and PostgreSQL rolls back.
struct InTransaction(Option<Lent>);

impl InTransaction {
    fn ended(mut self) {
        self.0 = None; // back to the pool
    }
}

impl Deref for InTransaction {
    type Target = Lent;

    fn deref(&self) -> &Lent {
        self.0.as_ref().expect("it is there until the end")
    }
}

impl Drop for InTransaction {
    fn drop(&mut self) {
        if let Some(lent) = self.0.take() {
            drop(Lent::take(lent));
        }
    }
}

/// Ends with the connection.
type Connection = JoinHandle<Result<(), tokio_postgres::Error>>;

async fn connect(config: &Config) -> Result<(Shared, Connection), tokio_postgres::Error> {
    let (client, connection) = config.connect(NoTls).await?;
    let connection = tokio::spawn(connection);
    Ok((prepare(client).await?, connection))
}

/// Makes the connection of one place again whenever it ends.
async fn keep_connected(config: Config, place: Arc<Place>, mut connection: Connection) {
    const PAUSE: Duration = Duration::from_millis(250);
    loop {
        let ended = connection.await;
        place.store(None);
        tracing::warn!("a connection to PostgreSQL ended: {ended:?}");
        connection = loop {
            sleep(PAUSE).await;
            if let Ok((shared, connection)) = connect(&config).await {
                place.store(Some(Arc::new(shared)));
                break connection;
            }
        }
    }
}

async fn prepare(client: Client) -> Result<Shared, tokio_postgres::Error> {
    let (customer, session, products, product, orders, order) = try_join!(
        client.prepare("select id, name, password_line from customers where email = $1"),
        client.prepare(
            "select c.id, c.email, c.name, s.expires_at
               from sessions s join customers c on c.id = s.customer_id
              where s.token_hash = $1 and s.expires_at > now()"
        ),
        client.prepare(
            "select id, name, price_cents, stock from products
              where category = $1 and id > $2 order by id limit 20"
        ),
        client.prepare(
            "select id, name, description, price_cents, stock from products where id = $1"
        ),
        client.prepare(
            "select id, placed_at, total_cents from orders
              where customer_id = $1 order by id desc limit 20"
        ),
        client.prepare(
            "select o.id, o.placed_at, o.total_cents, l.product_id, p.name, l.quantity, l.price_cents
               from orders o join order_lines l on l.order_id = o.id join products p on p.id = l.product_id
              where o.id = $1 and o.customer_id = $2 order by l.product_id"
        ),
    )?;
    Ok(Shared {
        techempower: techempower::Statements::prepare(&client).await?,
        client,
        customer,
        session,
        products,
        product,
        orders,
        order,
        owed: AtomicUsize::new(0),
    })
}
