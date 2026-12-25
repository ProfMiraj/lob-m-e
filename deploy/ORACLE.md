# Oracle Always Free runbook (T26)

The stack in `deploy/` on one Oracle Cloud Always Free Arm VM, for £0. The VM is disposable: the data that matters (event log, snapshots, ops audit log) is backed up off-box every day, and a lost VM is rebuilt from this page.

Status: an Oracle account exists, but nothing is deployed. **Nobody ran the commands of this page on an Oracle machine yet.** Until then the proof is CI: the `restore drill (arm64)` job in `.github/workflows/compose.yml` backs up, destroys the containers and volumes, restores and checks the data and health on an Arm runner, and the `images` job in `ci.yml` builds every image for `linux/amd64` and `linux/arm64`.

Limits below were read from the providers' pages on 2026-12-24 and 2026-12-25. Check them again before you start: they change.

## 1. Account and home region

1. Sign up for an Oracle Cloud Free Tier account. Oracle asks for a card to check identity.
2. Choose the **home region** with care. It cannot be changed later. Always Free compute and its volumes must be in the home region; volumes elsewhere are billed. Ampere A1 capacity differs by region: if creating the VM fails with "Out of host capacity", try the other availability domains of the region, set no fault domain, and retry later. It can take days. A script can ask through the API of Oracle until a machine is free (this repo has none). Do not change the shape to a paid one.
3. Do **not** upgrade the account to Pay As You Go. An upgrade makes charges above the Always Free limits possible. Oracle does not charge the card of an account that nobody upgraded.
4. The first 30 days are a trial with credits. Create only resources the console marks "Always Free-eligible". The trial also permits larger machines and a second one: do not use that. If the account has more than the free amount when the trial ends, Oracle disables all its Arm machines and deletes them after 30 days.

## 2. The VM

**The network, before the VM.** Console, Networking, Virtual cloud networks. An older console shows the same places in a list with the name Resources. The names of the tabs can differ from this page: part 2 of #97 checks them. Do not use the wizard of the console: it also makes a NAT gateway and a private subnet.

1. Create VCN: name `lob-m-e`, IPv4 CIDR block `10.0.0.0/16`.
2. Tab Gateways: create one internet gateway.
3. Tab Routing, the default route table, Add Route Rules: target type Internet Gateway, destination `0.0.0.0/0`.
4. Tab Security, Security Lists, the default security list, tab Security rules, Add Ingress Rules: the rules of section 3.
5. Tab Subnets, Create Subnet: regional, public, `10.0.0.0/24`, with the default route table and the default security list.

**The form of the VM:**

| Setting | Value | Why |
|---|---|---|
| Shape | `VM.Standard.A1.Flex`, 2 OCPU, 12 GB | The whole Always Free A1 allowance (1,500 OCPU-hours and 9,000 GB-hours a month). `check_caps.py` keeps the stack inside it. |
| Count | one VM | A second A1 VM would exceed the allowance. |
| Image | Canonical Ubuntu 24.04 (aarch64), not the image with "Minimal" in its name | Oracle: no Minimal Ubuntu on an Arm shape. The images are built and the restore drill runs on arm64 in CI. |
| Boot volume | 50 GB (the default) | 200 GB of boot and block volume is free in total. |
| Subnet | the one from step 5, with "Automatically assign public IPv4 address" switched on | Without a public address, nobody reaches the VM. |
| Public IP | ephemeral | It stays when the VM stops. It changes when the VM is rebuilt: section 8, step 11. |
| SSH key | a new ed25519 key pair, made on your own machine | Keep the private key off the VM and out of the repo. |
| Metadata service | no change in this form | Only version 2, but after the first login, see below. |

**The key and the first login,** on your own machine. Paste the line that `cat` prints into the form of the VM. The default user is `ubuntu`.

```bash
ssh-keygen -t ed25519 -f ~/.ssh/lob-m-e
cat ~/.ssh/lob-m-e.pub
ssh -i ~/.ssh/lob-m-e ubuntu@<public IP>
```

**The metadata service, after the first login.** Not in the form: Oracle does not list Ubuntu as an image for "Version 2 only", and warns that you may not be able to log in to an image that does not support it. In the console, open the instance, Instance metadata service, Edit: "Version 2 only". Then on the VM:

```bash
curl -s -o /dev/null -w '%{http_code}\n' http://169.254.169.254/opc/v1/instance/   # 404
curl -s -o /dev/null -w '%{http_code}\n' -H 'Authorization: Bearer Oracle' http://169.254.169.254/opc/v2/instance/   # 200
```

Log in a second time before you close the first session. If something fails, select both versions again and restart the instance in the console.

## 3. Firewall

The VCN security list is the firewall that counts. Docker publishes ports through its own iptables chains, so host tools such as `ufw` do not guard ports 80 and 443. Do not install `ufw`: Oracle warns that the machine can fail to start. Leave the host rules for 169.254.0.0/16 as they are: they protect the boot disk.

Ingress rules of the subnet's security list:

| Port | Source | Purpose |
|---|---|---|
| TCP 80 | `0.0.0.0/0` | HTTP; Caddy redirects to HTTPS and answers the Let's Encrypt challenge |
| TCP 443 | `0.0.0.0/0` | HTTPS |
| TCP 22 | your own IP as `/32` | SSH. Change the source of the default rule for port 22, which is `0.0.0.0/0`. |

To find your own IP, run `curl -4 -s https://checkip.amazonaws.com` on your own machine. If SSH gives a time-out later, look at this address first, and change the rule in the console.

Keep the two ICMP rules and the egress rule of the default list. Large answers need the ICMP rule for type 3 code 4.

Open no other port. Caddy also offers HTTP/3 on UDP 443: that port stays closed, and browsers then use TCP 443. Kafka, core (8080) and ops (8000) are reached only inside the Compose network.

**The site does not answer.** Look in this order. Ports 80 and 443 need no rule in the INPUT chain of the host.

1. On your own machine, `dig +short <name>` prints the public IP.
2. The security list has TCP 80 and 443.
3. On the VM, in `/opt/lob-m-e/deploy`, `docker compose ps -a` shows `0.0.0.0:443` at `caddy`. If it shows `127.0.0.1:443`, `LOB_PUBLISH_ADDRESS` is missing in `.env` (section 6): set it and run `docker compose up -d --wait`. If `caddy` is `Exited`: `docker compose up -d --wait caddy`.
4. The log of Caddy (section 6, "The certificate").
5. `sudo iptables -L FORWARD -n --line-numbers` shows the jumps to the chains of Docker before the REJECT line. If not: `sudo systemctl restart docker`.

Never run `netfilter-persistent save`, `netfilter-persistent reload` or `iptables-restore` on this machine. They save or delete the rules of Docker.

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
apt-config dump APT::Periodic::Unattended-Upgrade   # must show "1": the security updates of Ubuntu install by themselves
```

If it does not show `"1"`: `sudo dpkg-reconfigure unattended-upgrades`. Docker and a new kernel need a person: see the weekly check in section 7.

## 5. Docker, Compose, git and rclone

Install Docker Engine and the Compose plugin from Docker's apt repository, as in <https://docs.docker.com/engine/install/ubuntu/>:

```bash
sudo apt-get update && sudo apt-get install -y ca-certificates curl git tmux
sudo install -m 0755 -d /etc/apt/keyrings
sudo curl -fsSL https://download.docker.com/linux/ubuntu/gpg -o /etc/apt/keyrings/docker.asc
sudo chmod a+r /etc/apt/keyrings/docker.asc
echo "deb [arch=$(dpkg --print-architecture) signed-by=/etc/apt/keyrings/docker.asc] https://download.docker.com/linux/ubuntu $(. /etc/os-release && echo "$VERSION_CODENAME") stable" \
  | sudo tee /etc/apt/sources.list.d/docker.list >/dev/null
sudo apt-get update && sudo apt-get install -y docker-ce docker-ce-cli containerd.io docker-buildx-plugin docker-compose-plugin
sudo usermod -aG docker ubuntu   # the docker group is root-equivalent
```

Log out and log in again: only a new login has the group. Then:

```bash
docker run --rm hello-world   # "Hello from Docker!", without sudo
```

**rclone** does not come from Ubuntu. Version 1.60.1 of Ubuntu uses an old version of the B2 interface, which refuses the key of section 7. The first version that accepts this key is 1.73, and later ones closed security faults. So install the newest version from <https://rclone.org/downloads/>, with its checksum:

```bash
cd /tmp && v=1.76.1 && f=rclone-v$v-linux-arm64.deb \
  && curl -fsSLO https://downloads.rclone.org/v$v/$f \
  && curl -fsSL https://downloads.rclone.org/v$v/SHA256SUMS | grep " $f\$" | sha256sum -c - \
  && sudo apt-get install -y ./$f && rclone version
```

## 6. Deploy

Every rollout is from a recorded commit SHA: the newest commit of `main` with a green CI, and with the settings for a public address (T42) in it. Never put an older one on a public address, also not on the way back. Before T42, a stranger can fill the disk. Before `a429256`, Caddy also sends orders to the core, which has no login. One person deploys at a time: check that nobody else is in the middle of a deploy first.

**First time only,** in this order:

1. **The name.** It needs an A record with the public IP of the VM. The free way without an account is `203-0-113-7.nip.io` for the address 203.0.113.7 (section 9, "Domain").
2. **The DNS record.** On your own machine, `dig +short <name>` must print the public IP. Do not start before that.
3. **The code and the settings file:**
   ```bash
   sudo install -d -o ubuntu /opt/lob-m-e /var/backups/lob-m-e
   git clone https://github.com/ProfMiraj/lob-m-e.git /opt/lob-m-e
   cd /opt/lob-m-e/deploy && install -m 600 .env.example .env
   ```
4. **The settings.** Make a token for each person on the VM with `openssl rand -hex 32`. Open `.env` in an editor, for example `nano .env`, and set `LOB_DOMAIN` to the name, `LOB_PUBLISH_ADDRESS=0.0.0.0` and `LOB_OPS_TOKENS` ([README.md](README.md#real-domain) has their form). Paste the tokens in the editor, never into a command. `ANTHROPIC_API_KEY` stays empty, because each call of the model costs money.
5. **The start:** the first rollout below.

Give a token to a person only through a password manager or an encrypted chat. Without `LOB_OPS_TOKENS` in `.env`, the site shows the market data, but nobody can trade on the pages and nobody can approve ([README.md](README.md#people-who-use-the-approval-queue)).

**Before each rollout,** in a line of its own: `tmux new -A -s deploy`. The first build takes long, and outside of `tmux` it stops when the connection ends. The same command brings you back after a lost connection.

**The first rollout.** Caddy comes from its registry. The core, the pages and the ops service are built on the VM, natively for arm64:

```bash
cd /opt/lob-m-e && git fetch origin && git checkout --detach <SHA> && cd deploy
docker compose pull --ignore-buildable && docker compose up -d --build --wait
```

Then wait up to 10 minutes for the certificate. Each start of Caddy asks Let's Encrypt again, and 5 failed checks an hour are the limit. So correct the fault first, then start Caddy one time. After a closed port: `docker compose restart caddy`. After a wrong name in `.env`: `docker compose up -d --wait`, because `restart` does not read `.env` again.

**Each later rollout.** The backup comes before `git checkout`, because the set names the commit of the checkout. Compose does not see a change inside a mounted file, so the third line starts Caddy and the ops service again:

```bash
cd /opt/lob-m-e/deploy && ./backup.sh /var/backups/lob-m-e && cd .. && git fetch origin && git checkout --detach <SHA> && cd deploy
docker compose pull --ignore-buildable && docker compose up -d --build --wait
docker compose up -d --force-recreate --no-deps --wait caddy ops && docker image prune -f
```

After each rollout, `git rev-parse HEAD` prints the SHA that now runs: write it in the deploy note.

**The certificate.** A green `--wait` does not prove it, because the health check of Caddy asks only Caddy itself. On your own machine, `curl -sSI https://<name>/ | head -n 1` without a certificate error is the proof. If there is an error, look at the log on the VM:

```bash
docker compose logs caddy | grep -E 'certificate obtained|could not get certificate|will retry|challenge failed'
```

A good line names `acme-v02.api.letsencrypt.org`. `"issuer":"local"` means that `LOB_DOMAIN` is missing. No line is normal when Caddy took the certificate from its volume.

**The checks from outside,** after each rollout, on your own machine. Paste them line by line:

```bash
H=<name>; IP=$(dig +short A $H); echo "$IP"; dig +short AAAA $H
curl -sSI http://$H/ | grep -iE '^(HTTP|location)'
for p in / /book /trade /replay /benchmarks /ops /design; do curl -sSo /dev/null -w "%{http_code} $p\n" https://$H$p; done
curl -sSI https://$H/ | grep -iE '^(content-security-policy|referrer-policy|x-content-type-options|strict-transport-security)'
curl -sS --path-as-is -o /dev/null -w '%{http_code}\n' "https://$H/orders/1%2F..%2F..%2Fws%2F"
curl -sS https://$H/api/health
curl -sSo /dev/null -w '%{http_code}\n' https://$H/api/events
curl -sSo /dev/null -w '%{http_code}\n' https://$H/api/orders
curl -sSiN --http1.1 -m 3 -H "Origin: https://$H" -H 'Connection: Upgrade' -H 'Upgrade: websocket' -H 'Sec-WebSocket-Version: 13' -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==' https://$H/ws/ | head -c 600
curl -sSiN --http1.1 -m 3 -H 'Origin: https://example.org' -H 'Connection: Upgrade' -H 'Upgrade: websocket' -H 'Sec-WebSocket-Version: 13' -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==' https://$H/ws/ | head -n 1
curl -sS -m 5 http://$IP:8080/
curl -sS -m 5 http://$IP:8000/
curl -sS -m 5 telnet://$IP:9092
```

Then join another network, for example the hotspot of a phone, and ask for port 22: `curl -sS -m 5 telnet://$IP:22`.

| Line | Expected |
|---|---|
| 1 | the public IP of the VM, and no IPv6 address |
| 2 | 308, and `https://` in the location |
| 3 | seven times 200, and no certificate error. nginx gives 200 for each path, so open each page in a browser too |
| 4 | four headers, with the name of the site in the policy |
| 5 | 400 |
| 6 | `"status":"ok"` |
| 7 | 404 |
| 8 | 401. A 503 means that no token is set |
| 9 | `101` and `{"type":"snapshot"`. After 3 seconds comes `curl: (28) Operation timed out`: that is right, because the connection stayed open |
| 10 | 403 |
| 11 to 13, and port 22 | a time-out |

**The checks on the VM,** after the first rollout:

```bash
docker inspect -f '{{.Name}} {{.HostConfig.LogConfig.Type}}' $(docker ps -q)   # four times "local"
docker compose logs frontend                                                   # no access line
docker compose exec -T caddy nc -z -w 3 169.254.0.2 3260; echo "exit $?"       # must not be "exit 0"
```

The last line asks for the disk service of Oracle, where a container has no business. If it prints `exit 0`, stop Caddy, and solve this before the site is public.

**The way back:**

1. The same steps as a later rollout, with the commit from the file `COMMIT` of the set from before the rollout. Do this also when the build fails, or the next backup names the wrong commit. After 03:15 UTC the set is only off-box: fetch it with the two lines of section 8, step 6.
2. Only if the old core does not start, and `docker compose logs core` has `"event":"fatal"` with `is damaged after record 0`: the new version wrote another log format. These steps lose all orders after the set. Each one runs only if the one before it worked. The backup in the second line keeps the newer data, but its file `COMMIT` names the old commit: write down the new one. Only these three volumes go, never `caddy-data`:
   ```bash
   cd /opt/lob-m-e/deploy && set_dir=/var/backups/lob-m-e/<stamp> && ls "$set_dir/SHA256SUMS" \
     && docker compose stop core ops && ./backup.sh "$HOME/lob-m-e-refused" \
     && docker compose down \
     && docker volume rm deploy_event-log deploy_snapshots deploy_ops-data \
     && ./restore.sh "$set_dir" && docker compose up -d --wait
   ```

To close the site at once: `docker compose stop caddy`. Never run `docker compose down -v` on this machine: it deletes the event log, and also the certificates. Let's Encrypt gives the same name only 5 new ones in 7 days.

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

1. Create a private bucket, for example `lob-m-e-backups`. If this name is taken, choose another one and change it in each command of this page.
2. Add a lifecycle rule so old sets go: for example, hide files 30 days after upload and delete them 14 days after hiding. The key of the VM can hide a set, and a person can bring it back until it is deleted. So the 14 days must stay longer than the time between two weekly checks. Only the lifecycle rule deletes; the VM's key cannot. The number of days is the decider's (a retention change). One more retention option is also the decider's: Object Lock with a retention period (no key can delete or replace a set before it ends).
3. Create an application key restricted to that one bucket, with only the capabilities `listBuckets,listFiles,readFiles,writeFiles`. The console's "Read and Write" key also has `deleteFiles`, so whoever takes over the VM could wipe the off-box backups: do not use it. Create the key with the `b2` command-line tool on your own machine. First install it and log in: `brew install b2-tools && b2 account authorize`. Then, for example, `b2 key create --bucket lob-m-e-backups lob-m-e-vm listBuckets,listFiles,readFiles,writeFiles` (check `b2 key create --help` for your version). Keep the key ID and key in your password manager: the VM can be lost.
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

`rclone move` deletes the local copy only after the upload. The worst case loses the events since the last good backup: up to 24 hours. Nothing sends an alert when a backup fails or the site is down, so check weekly, but not near 03:15 UTC:

```bash
tail -n 5 ~/lob-m-e-backup.log
rclone lsf offbox:lob-m-e-backups --dirs-only | sort | tail -n 3   # the newest set must be from today
cd /opt/lob-m-e/deploy && docker compose exec -T ops python -m lob_ops.health --disk /data; echo "exit $?"   # 1: a state is raised, read the line
sudo apt-get update && sudo apt-get upgrade --with-new-pkgs   # also Docker and the kernel. A new Docker stops the site for a short time
docker compose ps                 # all four services are healthy again
ls /var/run/reboot-required       # "No such file" is good. If the file exists: sudo reboot
```

Log in to the console of Oracle at each weekly check too (section 9, "Idle reclaim").

### Restore drill on the live VM (monthly)

This restores the newest off-box set into a separate Compose project, `lob-drill`, so the live stack keeps running.

```bash
cd /opt/lob-m-e/deploy
latest=$(rclone lsf offbox:lob-m-e-backups --dirs-only | sort | tail -n 1)
rclone copy "offbox:lob-m-e-backups/$latest" "$HOME/lob-m-e-drill/$latest"
COMPOSE_PROJECT_NAME=lob-drill ./restore.sh "$HOME/lob-m-e-drill/$latest"
COMPOSE_PROJECT_NAME=lob-drill docker compose run --rm --no-deps -T core ls -la /data/event-log /data/snapshots
COMPOSE_PROJECT_NAME=lob-drill docker compose run --rm --no-deps -T core lob_replay /data/event-log/DEMO.log; echo "exit $?"
docker volume rm lob-drill_event-log lob-drill_snapshots lob-drill_ops-data && docker network rm -f lob-drill_default lob-drill_pages
docker network ls --filter name=lob-drill   # must show no network. If one stays, remove it by its name and correct the line above
rm -r "$HOME/lob-m-e-drill"
```

Pass if `restore.sh` prints `restored ...`, the listing shows the files of that day, and `lob_replay` ends with `exit 0` and a number of `records` that fits the orders that you know. An empty log also gives `exit 0` and a hash. `not clean after record N` can be a last write that the backup cut: repeat the drill with another set before you call the backup bad. Clean up with the exact volume names above, never with `docker compose down -v`: without the `COMPOSE_PROJECT_NAME` prefix that deletes the live data. Write the result (UTC date, set, pass or fail) as a comment on issue #26.

## 8. VM loss: recovery, step by step

Do the steps in order. The data window lost is from the newest off-box set to the loss.

1. **Confirm the loss.** In the console (Compute, Instances) the VM is terminated or reclaimed, or it does not answer SSH and a reboot from the console does not help. If its state is `Stopped`, it is not lost: press Start. The address stays the same. If the site answers again, stop here. If Start fails with "Out of host capacity", do not terminate the machine, because a new one needs the same capacity. Try Start again for some days.
2. **Confirm the backup.** In the B2 web console, find the newest set under `lob-m-e-backups` and note its UTC stamp.
3. **Free the allowance.** If the old instance still exists, terminate it and tick "permanently delete the attached boot volume". One VM uses the whole free A1 allowance, so a second one would not be free. This deletes everything on the old VM: do it only after step 2.
4. **Build the new VM:** sections 2, 3, 4 and 5 of this page. The network of section 2 exists: do not make a second one. Never have two machines at the same time, also not for one hour.
5. **Re-create the rclone remote** `offbox` with the bucket key from your password manager (section 7, B2 step 4).
6. **Fetch the newest set:**
   ```bash
   latest=$(rclone lsf offbox:lob-m-e-backups --dirs-only | sort | tail -n 1)
   rclone copy "offbox:lob-m-e-backups/$latest" "$HOME/lob-m-e-restore/$latest"
   ```
   After a new login the variable `latest` is empty. Run the first of these lines again before step 7 and before step 10.
7. **Check out the code the set came from:**
   ```bash
   sudo install -d -o ubuntu /opt/lob-m-e /var/backups/lob-m-e
   git clone https://github.com/ProfMiraj/lob-m-e.git /opt/lob-m-e
   cd /opt/lob-m-e && git checkout --detach "$(cat "$HOME/lob-m-e-restore/$latest/COMMIT")"
   cd deploy && diff docker-compose.yml "$HOME/lob-m-e-restore/$latest/docker-compose.yml" && diff Caddyfile "$HOME/lob-m-e-restore/$latest/Caddyfile"
   ```
8. **Re-create `deploy/.env`:** `install -m 600 .env.example .env`, then set `LOB_DOMAIN` and `LOB_PUBLISH_ADDRESS=0.0.0.0`. With a `nip.io` name, `LOB_DOMAIN` is the name of the new address (step 11). Nobody can trade on the pages or approve until you set `LOB_OPS_TOKENS` too ([README.md](README.md#people-who-use-the-approval-queue)). Make new tokens, but give each person the same account as before, from your list (section 7): the restored log has the orders and the position of each account, and another person with the number would get them.
9. **Get the images:** `docker compose pull --ignore-buildable && docker compose build`
10. **Restore the data:** `./restore.sh "$HOME/lob-m-e-restore/$latest"`. It must print `restored ...`.
11. **Point DNS at the new VM:** set the domain's A record to the new public IP. Wait until `dig +short <domain>` prints it. With a `nip.io` name there is no record to set: the new address gives a new name. Tell each person the new name. The old name can belong to a stranger later, so nobody must type a token there.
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

- **No paid services.** In Oracle Cloud: one A1 VM, its boot volume, the VCN with its security list and one internet gateway, an ephemeral public IP. Nothing else: no load balancer, no NAT gateway, no reserved IP, no paid shape, no block volume outside the home region.
- **Stay Free Tier.** Do not upgrade to Pay As You Go (section 1).
- **Budget alert.** Billing and Cost Management, Budgets: a monthly budget of 1 (£1 in a GBP account) on the root compartment. Alert rule 1: actual spend, absolute amount 0.01. Alert rule 2: forecast spend, 100%. Both email the owner. Any alert means something paid is on: find it in Cost Analysis and delete it.
- **Always Free limits to watch:**
  - A1 compute: 1,500 OCPU-hours and 9,000 GB-hours a month, that is one 2 OCPU / 12 GB VM always on. `check_caps.py` fails CI if the stack's caps exceed 2 OCPU / 12 GiB.
  - Boot and block volumes: 200 GB in total, home region only; 5 volume backups.
  - Outbound data: 10 TB a month.
  - Object Storage, if used: 20 GB and 50,000 API requests a month.
  - The off-box target's own limit (B2: 10 GB). The lifecycle rule keeps the sets under it.
- **Idle reclaim.** Oracle may reclaim an Always Free VM that is idle for 7 days: CPU 95th percentile under 20%, network under 20% and, for A1, memory under 20%. A quiet showcase can meet all three. This risk is accepted (design-doc/02, section 9). The defence is the daily off-box backup and section 8. Oracle can also close an account: its [Free Tier FAQ](https://www.oracle.com/cloud/free/faq/) says that an account that is idle for 30 days or more can be suspended or terminated. So log in to the console at each weekly check.
- **Allowance shrink.** The A1 allowance has shrunk before. If it shrinks again, cut the caps in `docker-compose.yml` (optional profiles first, core last) until `check_caps.py` passes against the new budget.
- **GitHub.** The repo is public, so CI on GitHub's standard runners, the Arm runner included, costs nothing. CI pushes no image and uses no secret.
- **Domain.** A paid domain is not required: any name whose A record points at the VM works with Caddy. The free way without an account is `nip.io`: `203-0-113-7.nip.io` is the address 203.0.113.7. A new address gives a new name. All users of `nip.io` share one limit at Let's Encrypt. If the log of Caddy says `too many certificates`, wait first: Caddy tries again by itself. `sslip.io` works in the same way and has a limit of its own, but this limit was full in February and May 2026. Some company networks and DNS filters block both. So open the site from another network before you give the link to somebody.

Check monthly: Oracle Cost Analysis shows 0.00, and the B2 bucket is under 10 GB. Look also for new versions of Caddy and nginx, because no `apt` command updates them. If a release closes a security fault, change the version and the digest in `deploy/docker-compose.yml` or `frontend/Dockerfile` with a pull request. `rclone version --check` shows if rclone has a new one.
