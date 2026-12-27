# Scratch: services and hosts are two tables

For the findings of the reader on 4874a69e5. Removed before the report; what stays goes to
decision 0261 (G) and the headers.

**The fault in the shape.** `browse_table` had one list of services, each with a copy of its
host's name, addresses and question times, one table for each type; `service_book` made its
list anew from all of them at each look. So one host was asked for by each of its services,
had room for one address, and every step went over everything.

**The table** (`mdns::browse_table`, one for a link and family, with all types of the kind):

- *services*, by name; *hosts*, by name, each with all its addresses and its own question
  times, for as long as a service is there; *senders*, by address, with the number of their
  services and their turn. Found in a tree over a keyed hash, which needs no block that
  grows.
- each service and host is in a heap by its next time, and, when a question about it is due,
  in a second one by its order: records that end soon, then first questions with the senders
  in turn, then repeats. A question's next time is counted from now, never from the last.
- who changed is in a list, which the driver empties. Nothing else is looked at.

**The book** (`net::detail::service_book`): the services of one name for a person are a
group, over links, families and types: 128 at the most. When one of them changes, its group
alone is divided anew: two belong together with one type on one link, one host's name, or one
address on one link. The parts then take the entries that the program knows, those that it was
told of first. Nothing is remembered but what the program was told.

**Who ends first.** A service goes when its pointer is over and the driver has heard that; a
host with its last service; a sender with its last service and host; a group with its last
service and entry. A link that goes takes its services out of their groups before its tables
end. A view is good until the table is called again: no pointer to a host is kept.

**`most`.** A place for whoever comes. When all are taken, one of a sender that has more than
half of them makes room for another sender's.

**Memory that is refused** is asked for again a second later, and that time is news's.
