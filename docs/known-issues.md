# Known issues

What JanusOS cannot do yet and what can go wrong, for whoever wears the watch. How to install, update and
repair it is said by the [install page](https://github.com/JanusOS-Project/Janus-WebOTA#readme).

## Before you install

- **There is no way back without opening the watch.** The first installation erases the watch's own firmware
  and its data. The page offers to save them first, which takes more than half an hour, but only a serial line
  inside the case can put them back.
- It is for the watches that a release has [files for](development/release.md#which-file-for-which-watch): the
  HK10 Pro Max+, and the HK10 ULTRA3 from the first release that names it on. Do not put the files of one on the
  other. The HK10 Pro Max has no release, as nobody has tried one on it yet.
- The page needs Chrome or Edge, on a computer or an Android phone. No browser of an iPhone or an iPad can do it.
- A watch that a JBM from before 0.0.1 took over keeps its slots in their
  [old places](architecture/boot-manager.md#a-watch-from-before-001) and is updated there. If its first partition
  table runs that JBM's slot B, it is not known to this one: it can be backed up and load programs into RAM, but
  nothing can be installed on it.

## What it does not have

- The [heart rate](architecture/heart-rate.md) on a watch without the sensor for it, blood oxygen, sleep and any sport
  but steps
- Notifications, calls and weather
- Music of its own. [Now Playing](architecture/now-playing.md) is a remote control for the player on the phone
- Sound: neither the speaker nor the microphone is used
- Languages other than English and Chinese
- Arabic, Hebrew, Thai and Indian letters and emoji: each is a box in a title that the phone plays
- An app for the iPhone. The [one for Android](https://github.com/JanusOS-Project/Janus-App) needs Android 12
- Updates by the phone app. The install page brings them

## While it is installed or updated

- Keep the watch on its charger. A cut at any single moment leaves a watch that starts and goes on by itself. This
  was tried by resetting a watch's main board at such moments and by cutting simulated writes. How a flash
  chip fares when its power really goes while it erases was not tried.
- One case is left in which the watch does not start any more. It takes two faults: an update of JBM is cut
  while it goes into slot A, and the backup of the partition table is lost before the next start,
  which [repairs slot A](architecture/boot-manager.md#jbms-update-and-the-partition-tables).
- For two minutes after a restart JBM and JanusOS may let in only the page that was connected before. Another
  one is told that the watch is busy.
- The watch takes one connection at a time. If the page does not find it, disconnect the phone.

## With a phone

- If a paired phone does not find its watch any more although the watch runs JanusOS, remove the watch in
  Android's Bluetooth settings and pair it again. This can happen after JBM ran without being able to
  tell that a phone is paired.
- The watch remembers four phones. A fifth one takes the place of the one paired with longest ago.

## Your data

- The watch keeps its settings, its steps and the keys of paired phones in its flash. They go to a phone you
  paired and to nobody else, over an encrypted connection. The phone app uses the network for one thing: it reads
  the public list of versions on the site of the install page, when you ask for it, or once a day if you turn that
  on. It sends nothing about you or the watch, but a site sees the network address of whoever reads it.
- The install page runs in your browser and sends nothing but to the watch. What a server that hosts it sees of a
  visit is up to who runs that.
- A client you allow on the watch can read all of its flash, as a backup does, and install programs. Allow one only
  if the [numbers are the same](architecture/link-session.md#what-it-does-not-protect-against) on both sides.
- The packages are signed with the [example keys](development/release.md#before-the-first-release) that SiFli
  publishes, so the signature does not say who made one. Take it from the release and compare its sum with
  `SHA256SUMS`. Those of the install page have been compared with it.
- Anybody nearby can see that there is a watch with JanusOS, its model and its version. Its Bluetooth address
  stays the same.
- There is no reset that erases everything yet. Before you give the watch away, remove the phones in Settings. The
  history of steps stays on it.
