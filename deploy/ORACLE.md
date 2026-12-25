# Oracle Always Free runbook (T26)

The stack in `deploy/` on one Oracle Cloud Always Free Arm VM, for £0. The VM is disposable: the data that matters (event log, snapshots, ops audit log) is backed up off-box every day, and a lost VM is rebuilt from this page.

Status: no Oracle account exists yet. Creating it needs a card and is the owner's step. Until then the proof is CI: the `restore drill (arm64)` job in `.github/workflows/compose.yml` backs up, destroys the containers and volumes, restores and checks the data and health on an Arm runner, and the `images` job in `ci.yml` builds every image for `linux/amd64` and `linux/arm64`.

Limits below were read from the providers' pages on 2026-12-24. Check them again before you sign up: they change.

## 1. Account and home region

1. Sign up for an Oracle Cloud Free Tier account. Oracle asks for a card to check identity.
2. Choose the **home region** with care. It cannot be changed later. Always Free compute and its volumes must be in the home region; volumes elsewhere are billed. Ampere A1 capacity differs by region: if creating the VM fails with "Out of host capacity", retry later. Do not change the shape to a paid one.
3. Do **not** upgrade the account to Pay As You Go. An upgrade makes charges above the Always Free limits possible. This is the decider's call; this runbook assumes Free Tier.
4. The first 30 days are a trial with credits. Create only resources the console marks "Always Free-eligible".

## 2. The VM

| Setting | Value | Why |
|---|---|---|
| Shape | `VM.Standard.A1.Flex`, 2 OCPU, 12 GB | The whole Always Free A1 allowance (1,500 OCPU-hours and 9,000 GB-hours a month). `check_caps.py` keeps the stack inside it. |
| Count | one VM | A second A1 VM would exceed the allowance. |
| Image | Canonical Ubuntu 24.04 (aarch64) | The images are built and the restore drill runs on arm64 in CI. |
| Boot volume | 50 GB (the default) | 200 GB of boot and block volume is free in total. |
| Public IP | ephemeral | It changes when the VM is rebuilt: update the DNS A record then. |
| SSH key | a new ed25519 key pair, made on your own machine | Keep the private key off the VM and out of the repo. |

The default user is `ubuntu`.

## 3. Firewall

The VCN security list is the firewall that counts. Docker publishes ports through its own iptables chains, so host tools such as `ufw` do not guard ports 80 and 443.

Ingress rules of the subnet's security list:

| Port | Source | Purpose |
|---|---|---|
| TCP 80 | `0.0.0.0/0` | HTTP; Caddy redirects to HTTPS and answers the Let's Encrypt challenge |
| TCP 443 | `0.0.0.0/0` | HTTPS |
| TCP 22 | your own IP as `/32` | SSH. Delete the default `0.0.0.0/0` rule for port 22. When your IP changes, edit this rule in the console. |

Open no other port. Kafka, core (8080) and ops (8000) are reached only inside the Compose network.

Oracle's Ubuntu images also ship host iptables rules that reject everything but SSH. If `https://<domain>/` does not answer once the security list is open and `.env` has `LOB_PUBLISH_ADDRESS=0.0.0.0` (section 6), allow 80 and 443 on the host too:

```bash
sudo iptables -I INPUT 6 -m state --state NEW -p tcp --dport 80 -j ACCEPT
sudo iptables -I INPUT 6 -m state --state NEW -p tcp --dport 443 -j ACCEPT
sudo netfilter-persistent save
```

## 4. SSH hardening

Keep your current SSH session open until a new login works. sshd keeps the first value it reads and reads `sshd_config.d/*.conf` in name order, so the file name starts with `00-`: a cloud-init `50-cloud-init.conf` with `PasswordAuthentication yes` must not win.

```bash
sudo tee /etc/ssh/sshd_config.d/00-lob-m-e.conf >/dev/null <<'EOF'
PasswordAuthentication no
KbdInteractiveAuthentication no
PermitRootLogin no
AllowUsers ubuntu
EOF
sudo sshd -t && sudo systemctl reload ssh
sudo sshd -T | grep -iE '^(passwordauthentication|kbdinteractiveauthentication|permitrootlogin) '   # each of the 3 lines must say "no"
systemctl is-enabled unattended-upgrades   # must print "enabled": security updates install by themselves
```

## 5. Docker, Compose, git and rclone

Install Docker Engine and the Compose plugin from Docker's apt repository, as in <https://docs.docker.com/engine/install/ubuntu/>:

```bash
sudo apt-get update && sudo apt-get install -y ca-certificates curl git rclone
sudo install -m 0755 -d /etc/apt/keyrings
sudo curl -fsSL https://download.docker.com/linux/ubuntu/gpg -o /etc/apt/keyrings/docker.asc
sudo chmod a+r /etc/apt/keyrings/docker.asc
echo "deb [arch=$(dpkg --print-architecture) signed-by=/etc/apt/keyrings/docker.asc] https://download.docker.com/linux/ubuntu $(. /etc/os-release && echo "$VERSION_CODENAME") stable" \
  | sudo tee /etc/apt/sources.list.d/docker.list >/dev/null
sudo apt-get update && sudo apt-get install -y docker-ce docker-ce-cli containerd.io docker-buildx-plugin docker-compose-plugin
sudo usermod -aG docker ubuntu   # log out and in again; the docker group is root-equivalent
docker compose version
```

## 6. Deploy

Every rollout is from a recorded commit SHA. One person deploys at a time: check that nobody else is in the middle of a deploy first.

First time only:

```bash
sudo install -d -o ubuntu /opt/lob-m-e /var/backups/lob-m-e
git clone https://github.com/ProfMiraj/lob-m-e.git /opt/lob-m-e
cd /opt/lob-m-e/deploy && install -m 600 .env.example .env   # then set LOB_DOMAIN and LOB_PUBLISH_ADDRESS=0.0.0.0 in .env (deploy/README.md, "Real domain")
```

Without `LOB_OPS_TOKENS` in `.env`, the site shows the market data, but nobody can trade on the pages and nobody can approve ([README.md](README.md#people-who-use-the-approval-queue)).

Each rollout:

```bash
cd /opt/lob-m-e && git fetch origin && git checkout --detach <SHA>
cd deploy
docker compose pull --ignore-buildable   # the pinned third-party images (Caddy)
docker compose up -d --build --wait      # core, frontend and ops are built on the VM, natively for arm64
git rev-parse HEAD                       # the SHA now running: write it in the deploy note
curl -fsS -o /dev/null -w '%{http_code}\n' https://<domain>/   # 200
curl -fsS https://<domain>/api/health    # the core: "status":"ok"
```

The app images are built on the VM today. Pulling them from a registry instead needs them published (a push token and a registry), which is a later issue.

A deploy from GitHub Actions is not built yet. When it is, its secrets live only in a GitHub environment with the decider as required reviewer, named `ORACLE_SSH_HOST`, `ORACLE_SSH_USER`, `ORACLE_SSH_PRIVATE_KEY` and `ORACLE_SSH_KNOWN_HOSTS`, and it never runs on pull requests. It also needs SSH reachable from the runner, which conflicts with "port 22 from your IP only": that trade-off is the decider's.

## 7. Backups

`deploy/backup.sh DEST` pauses core and ops for the copy, then writes a new set `DEST/<UTC stamp>/` with:

- `core.tar.gz`: the `event-log` and `snapshots` volumes, without the lock file of the log;
- `ops.tar.gz`: the `ops-data` volume (the approval queue and the audit log);
- `docker-compose.yml`, `Caddyfile` and `COMMIT` (the deployed SHA);
- `SHA256SUMS` over all of them.

It never copies `deploy/.env`: re-create that by hand. So no backup says which account belongs to which person. Keep a list of the names and the numbers of the accounts, without the tokens, in another place, for example in your password manager. It does not copy Caddy's certificates (Caddy gets new ones) or Kafka's data (downstream only).

`deploy/restore.sh SET_DIR` checks the checksums, then refuses if the stack still has containers or if a volume holds data. It never overwrites data.

### Off-box target

| Option | £0 limit (as published) | Survives loss of the Oracle account | Notes |
|---|---|---|---|
| **Backblaze B2 (recommended)** | First 10 GB of storage free; egress free up to 3x the average monthly storage; Class A, B and C calls free; Class D: 2,500 a day free | yes | rclone `b2` backend. Not verified: whether an account with no card is hard-capped at the free amount. Check at sign-up and add no card. |
| Oracle Object Storage | 20 GB; 50,000 API requests a month | no: same account | Oracle: "If you are using more than the 20-GB limit when your Free Trial ends, all of your objects will be deleted." |
| Cloudflare R2 | 10 GB-month Standard storage; 1 million Class A and 10 million Class B operations a month; egress free | yes | Paid above the free tier. Whether a card is needed to enable it: not verified. |
| Your own computer | £0 | yes | It must be on at backup time, and it needs SSH into the VM. |

Sources: <https://www.backblaze.com/cloud-storage/pricing>, <https://www.backblaze.com/cloud-storage/transaction-pricing>, <https://docs.oracle.com/en-us/iaas/Content/FreeTier/freetier_topic-Always_Free_Resources.htm>, <https://developers.cloudflare.com/r2/pricing/>.

**Recommendation: Backblaze B2.** It is a different provider, so the backups survive what loses the VM: an idle reclaim, a lost Oracle account, a region problem. 10 GB is far above a showcase event log. Restores cost nothing in egress. **The final choice is the decider's.**

Set-up for B2 (the owner's step):

1. Create a private bucket, for example `lob-m-e-backups`.
2. Add a lifecycle rule so old sets go: for example, hide files 30 days after upload and delete them 1 day after hiding. Only the lifecycle rule deletes; the VM's key cannot. The number of days is the decider's (a retention change). Two more retention options are also the decider's: Object Lock with a retention period (no key can delete or replace a set before it ends), and a longer hide-to-delete delay (a hidden set can be unhidden until it is deleted).
3. Create an application key restricted to that one bucket, with only the capabilities `listBuckets,listFiles,readFiles,writeFiles`. The console's "Read and Write" key also has `deleteFiles`, so whoever takes over the VM could wipe the off-box backups: do not use it. Create the key with the `b2` command-line tool on your own machine, for example `b2 key create --bucket lob-m-e-backups lob-m-e-vm listBuckets,listFiles,readFiles,writeFiles` (check `b2 key create --help` for your version). Keep the key ID and key in your password manager: the VM can be lost.
4. On the VM run `rclone config` and add a remote named `offbox` of type `b2` with that key. rclone stores it in `~/.config/rclone/rclone.conf`. Never commit or print that file.
5. Check the key: the upload works and a hard delete is refused.
   ```bash
   cd /opt/lob-m-e/deploy && ./backup.sh /var/backups/lob-m-e && rclone move /var/backups/lob-m-e offbox:lob-m-e-backups --delete-empty-src-dirs
   set_dir=$(rclone lsf offbox:lob-m-e-backups --dirs-only | sort | tail -n 1); echo "$set_dir"   # the set just made
   rclone deletefile --b2-hard-delete "offbox:lob-m-e-backups/${set_dir}COMMIT" && echo "KEY CAN DELETE: revoke it and make a new one"
   ```
   The last command must fail with an authorisation error. `rclone move` deletes only the local copy, so the key needs no delete right.

### Schedule

Daily at 03:15 UTC (`crontab -e` as `ubuntu`; the VM clock is UTC):

```cron
15 3 * * * cd /opt/lob-m-e/deploy && { ./backup.sh /var/backups/lob-m-e && rclone move /var/backups/lob-m-e offbox:lob-m-e-backups --delete-empty-src-dirs; } >>"$HOME/lob-m-e-backup.log" 2>&1 || echo "$(date -u) BACKUP FAILED" >>"$HOME/lob-m-e-backup.log"
```

`rclone move` deletes the local copy only after the upload. The worst case loses the events since the last good backup: up to 24 hours. Nothing sends an alert when a backup fails, so check weekly:

```bash
tail -n 5 ~/lob-m-e-backup.log
rclone lsf offbox:lob-m-e-backups --dirs-only | sort | tail -n 3   # the newest set must be from today
```

### Restore drill on the live VM (monthly)

This restores the newest off-box set into a separate Compose project, `lob-drill`, so the live stack keeps running.

```bash
cd /opt/lob-m-e/deploy
latest=$(rclone lsf offbox:lob-m-e-backups --dirs-only | sort | tail -n 1)
rclone copy "offbox:lob-m-e-backups/$latest" "$HOME/lob-m-e-drill/$latest"
COMPOSE_PROJECT_NAME=lob-drill ./restore.sh "$HOME/lob-m-e-drill/$latest"
COMPOSE_PROJECT_NAME=lob-drill docker compose run --rm --no-deps -T core ls -la /data/event-log /data/snapshots
docker volume rm lob-drill_event-log lob-drill_snapshots lob-drill_ops-data && docker network rm lob-drill_default
rm -r "$HOME/lob-m-e-drill"
```

Pass if `restore.sh` prints `restored ...` and the listing shows the files of that day. Clean up with the exact volume names above, never with `docker compose down -v`: without the `COMPOSE_PROJECT_NAME` prefix that deletes the live data. Write the result (UTC date, set, pass or fail) as a comment on issue #26.

## 8. VM loss: recovery, step by step

Do the steps in order. The data window lost is from the newest off-box set to the loss.

1. **Confirm the loss.** In the console (Compute, Instances) the VM is terminated or reclaimed, or it does not answer SSH and a reboot from the console does not help.
2. **Confirm the backup.** In the B2 web console, find the newest set under `lob-m-e-backups` and note its UTC stamp.
3. **Free the allowance.** If the old instance still exists, terminate it and tick "permanently delete the attached boot volume". One VM uses the whole free A1 allowance, so a second one would not be free. This deletes everything on the old VM: do it only after step 2.
4. **Build the new VM:** sections 2, 3, 4 and 5 of this page.
5. **Re-create the rclone remote** `offbox` with the bucket key from your password manager (section 7, B2 step 4).
6. **Fetch the newest set:**
   ```bash
   latest=$(rclone lsf offbox:lob-m-e-backups --dirs-only | sort | tail -n 1)
   rclone copy "offbox:lob-m-e-backups/$latest" "$HOME/lob-m-e-restore/$latest"
   ```
7. **Check out the code the set came from:**
   ```bash
   sudo install -d -o ubuntu /opt/lob-m-e /var/backups/lob-m-e
   git clone https://github.com/ProfMiraj/lob-m-e.git /opt/lob-m-e
   cd /opt/lob-m-e && git checkout --detach "$(cat "$HOME/lob-m-e-restore/$latest/COMMIT")"
   cd deploy && diff docker-compose.yml "$HOME/lob-m-e-restore/$latest/docker-compose.yml" && diff Caddyfile "$HOME/lob-m-e-restore/$latest/Caddyfile"
   ```
8. **Re-create `deploy/.env`:** `install -m 600 .env.example .env`, then set `LOB_DOMAIN` and `LOB_PUBLISH_ADDRESS=0.0.0.0`. Nobody can trade on the pages or approve until you set `LOB_OPS_TOKENS` too ([README.md](README.md#people-who-use-the-approval-queue)). Make new tokens, but give each person the same account as before, from your list (section 7): the restored log has the orders and the position of each account, and another person with the number would get them.
9. **Get the images:** `docker compose pull --ignore-buildable && docker compose build`
10. **Restore the data:** `./restore.sh "$HOME/lob-m-e-restore/$latest"`. It must print `restored ...`.
11. **Point DNS at the new VM:** set the domain's A record to the new public IP. Wait until `dig +short <domain>` prints it.
12. **Start and check:**
    ```bash
    docker compose up -d --wait
    docker compose ps                                              # every service healthy
    curl -fsS -o /dev/null -w '%{http_code}\n' https://<domain>/   # 200
    curl -fsS https://<domain>/api/health                          # the core: "status":"ok"
    ```
13. **Restart backups:** install the cron line (section 7), run it once by hand, and check that the new set arrives off-box.
14. **Catch up:** if `main` has moved past the restored commit, deploy `main`'s SHA (section 6).
15. **Record:** UTC times of loss and recovery, the set restored, the SHA live, and the data window lost.

## 9. £0 guardrails

- **No paid services.** In Oracle Cloud: one A1 VM, its boot volume, the VCN with its security list, an ephemeral public IP. Nothing else: no load balancer, no reserved IP, no paid shape, no block volume outside the home region.
- **Stay Free Tier.** Do not upgrade to Pay As You Go (section 1).
- **Budget alert.** Billing and Cost Management, Budgets: a monthly budget of 1 (£1 in a GBP account) on the root compartment. Alert rule 1: actual spend, absolute amount 0.01. Alert rule 2: forecast spend, 100%. Both email the owner. Any alert means something paid is on: find it in Cost Analysis and delete it.
- **Always Free limits to watch:**
  - A1 compute: 1,500 OCPU-hours and 9,000 GB-hours a month, that is one 2 OCPU / 12 GB VM always on. `check_caps.py` fails CI if the stack's caps exceed 2 OCPU / 12 GiB.
  - Boot and block volumes: 200 GB in total, home region only; 5 volume backups.
  - Outbound data: 10 TB a month.
  - Object Storage, if used: 20 GB and 50,000 API requests a month.
  - The off-box target's own limit (B2: 10 GB). The lifecycle rule keeps the sets under it.
- **Idle reclaim.** Oracle may reclaim an Always Free VM that is idle for 7 days: CPU 95th percentile under 20%, network under 20% and, for A1, memory under 20%. A quiet showcase can meet all three. This risk is accepted (design-doc/02, section 9). The defence is the daily off-box backup and section 8.
- **Allowance shrink.** The A1 allowance has shrunk before. If it shrinks again, cut the caps in `docker-compose.yml` (optional profiles first, core last) until `check_caps.py` passes against the new budget.
- **GitHub.** The repo is public, so CI on GitHub's standard runners, the Arm runner included, costs nothing. CI pushes no image and uses no secret.
- **Domain.** A paid domain is not required: any name whose A record points at the VM works with Caddy. Which name to use is the decider's.

Check monthly: Oracle Cost Analysis shows 0.00, and the B2 bucket is under 10 GB.
