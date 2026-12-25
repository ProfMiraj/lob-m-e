# Failure modes

See design-doc/01 section 9 and design-doc/02 sections 6/10. Crash of the core: [runbooks/crash-recovery.md](runbooks/crash-recovery.md) (T12). Loss of the VM, backup and restore: [deploy/ORACLE.md](../deploy/ORACLE.md) (T26). Old data, overload, disk and the age of the backup: the [health check](../ops/README.md#health-check-t28) (T28).

## The Python service is down

- **What stops:** the order routes and the approval queue. Nobody can trade through the service.
- **What goes on:** matching, the event log, the book and `/ws/`. The open orders stay in the book, and they can trade.
- **What a person does not know:** if an order that got no answer is in the core.
- **What to do:** start the service again. Then read the open orders and the position, or send the same order again with
  the same `client_id`. It never executes twice: if the core has the first one, the answer is 400
  `duplicate_client_order_id`.
- **The test:** `test_failures.py`, which `ctest` runs. It kills the service with `SIGKILL` while two people send orders. Then a
  new order at the core shows in the book and on `/ws/`. After a new start the orders go on, and the event log has each order
  one time. It also kills the service while an order that trades at once waits in the core. The person gets no answer, the
  core runs the order, and the same order again gets 400. The position does not change a second time.

The same test kills the core at random moments and lets it stand still for 5 seconds. What each status then says about an order
is in [ops-api.md](ops-api.md), section Order routes.
