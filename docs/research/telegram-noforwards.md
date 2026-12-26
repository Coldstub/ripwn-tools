# Where “Restrict saving content” lives in Telegram Desktop

Reversing the `noforwards` gate in a 7.3.3 x64 build: what the client checks, which bit answers, what a three-byte patch buys, and what the server still decides.

ReaTeam · ripwend · <https://t.me/ripwned>

[INFO] Telegram Desktop version during analysis: 7.3.3 (`Launched version: 7003003`)

[INFO] Target build SHA-256: `db0c5208cdfe00732fc96e4092410c7909f777113d80c82e035d7b5cd748dc94`. An unsigned `MinSizeRel` build, not the vendor's file. See Section 0.

[INFO] Vendor reference SHA-256: `cee6f5f0e1f9556e827fb65c9eb422dbee3eca7b7723a29d6f1502756e6ca666`, from `td-portable-win-x64-7.3.3.zip`, GitHub release `v7.3.3`

[INFO] Source reference: `telegramdesktop/tdesktop`, tag `v7.3.3`. Tools: IDA Pro 9.3, x64dbg snapshot `2026-05-27`, Windows 10.0.19045

[INFO] Follow-up: the 7.5.3 and 7.5.4 overlay-gate era (new gate chain, new RVAs, live `--check` verification on 7.5.4 2026-12-25) is in [Appendix E](#appendix-e-follow-up-the-75x-overlay-gate). The ram_patcher's build records in [`registry/*.json`](../registry/) are canon for every version covered here.

## Conclusion first

The client-side half of Telegram's “Restrict saving content” setting is a set of one-bit getters. For a channel, the restriction is bit 20 of a flag word at `ChannelData+0x488`, and the check is five instructions. Overwriting it with `mov eax,1; ret` restores **Save As** in the media viewer. That was confirmed in the debugger in both directions before anything was changed.

The findings, before the walk through them:

1. The folder said 7.2.9. The file was 7.3.3, and it was not the vendor's build. Every address below belongs to the file's hash.
2. A string search does not reach the gate. The UI text is one packed language pack, and the code asks for it by integer key.
3. Sweeping for the wire bit, bit 27, gives 137 hits and no gates. The client keeps the rule in its own enums: bit 20 for channels, 8 for basic groups, 29 and 30 for private chats, 17 for messages.
4. The names came from what the build leaks: `Unexpected: …` assert messages, RTTI names that quote the enclosing function, and assert line numbers that double as a source map.
5. One dispatcher, `PeerData::allowsForwarding`, tail-jumps to the right one-bit test for the peer's type.
6. The debugger confirmed it both ways. The same expression reads `0` in a normal channel and `0x100000` in a restricted one.
7. Replacing the channel test with `mov eax,1; ret` brings Save As back.
8. Forwarding is a different matter. The patched client sends the request and the server answers `400 CHAT_FORWARDS_RESTRICTED`. Nothing is created and nothing is shown.

Two limits to keep in mind while reading:

- **Which binary.** The build I reversed reports the same version as the vendor's 7.3.3 and comes from the same source revision, but it is a different compile: unsigned, `MinSizeRel`, a different hash. [Section 0](#0-which-binary) covers both builds, and [Section 7](#7-the-patch) maps the gates onto the vendor build.
- **What was actually run.** One gate (channels) was verified at runtime, and one operation (Save As on a video) was exercised end to end. Everything else is read from the file and from the upstream source, and is labelled that way.

How the evidence is labelled:

- `[file]`: read from the binary on disk. The hash is in Section 0.
- `[run]`: observed live in x64dbg or in the client's own log.
- `[src]`: Telegram Desktop source, tag `v7.3.3`.
- `[ida]`: static reading from the IDA session, as captured.
- `[guess]`: inference, not verified.

**Contents**

1. [Which binary](#0-which-binary)
2. [The question and the string search](#1-the-question-and-the-string-search)
3. [Dead end: sweeping for the wire bit](#2-dead-end-sweeping-for-the-wire-bit)
4. [Oracles](#3-oracles)
5. [The gate chain](#4-the-gate-chain)
6. [One flag, four encodings](#5-one-flag-four-encodings)
7. [Proof in the debugger](#6-proof-in-the-debugger)
8. [The patch](#7-the-patch)
9. [The wall: forwarding](#8-the-wall-forwarding)
10. [Rejected hypotheses](#9-rejected-hypotheses)
11. [Limits and open questions](#10-limits-and-open-questions)
12. [Reproducing it](#reproducing-it)
13. [Appendix A. Address map](#appendix-a-address-map)
14. [Appendix B. Struct map](#appendix-b-struct-map)
15. [Appendix C. Scripts](#appendix-c-scripts)
16. [Appendix D. Figure index](#appendix-d-figure-index)
17. [Appendix E. Follow-up: the 7.5.x overlay gate](#appendix-e-follow-up-the-75x-overlay-gate)

## 0. Which binary

The folder was named `td-portable-win-x64-7.2.9`. That is not what was inside it.

The analysed `Telegram.exe` hashes to `db0c5208…dc94`. It is 255,685,632 bytes and was linked on 2026-10-22 at 11:02:04 UTC (`TimeDateStamp` `0x6AD9ED2C`). Its version resource says 7.3.3.0, Telegram Desktop, Telegram FZ-LLC. Its PDB path is `C:\TBuild\tdesktop\out\MinSizeRel\Telegram.pdb`. It carries no signature: the Certificate directory is empty. And it keeps its asserts: 858 `Unexpected: ` messages, plus 737 source-path strings covering 716 source files.

The vendor's release for the same version is a different file. `td-portable-win-x64-7.3.3.zip` from the tdesktop GitHub release `v7.3.3` holds a `Telegram.exe` that hashes to `cee6f5f0…a666`. It is 250,053,160 bytes and was linked on 2026-10-21 at 20:12:50 UTC (`TimeDateStamp` `0x6AD91CC2`). Its version resource is identical. Its PDB path is `C:\Telegram\tx64\out\Release\Telegram.pdb`. Its signature is valid. And its asserts are cut down: 799 `Unexpected: ` messages and no source paths at all.

The client's own log agreed with the file, not with the folder `[run]`:

```
Launched version: 7003003, install beta: [FALSE], debug mode: [FALSE]
```

The two files differ from offset 60, inside the PE header, onward. `Updater.exe` in the same folder does carry a valid Telegram FZ-LLC signature, so the missing signature is specific to this `Telegram.exe`.

Both builds come from the same source revision. Two line numbers embedded in the analysed build's asserts land exactly on their statements at tag `v7.3.3`, which is shown in [Section 3](#3-oracles). What differs is how it was compiled. The vendor's `Release` build inlines the tiny getters and strips the file names. The analysed `MinSizeRel` build keeps both, which is why the methods below worked on it.

Where this build came from could not be traced. It is not the vendor's file. If you find a binary like this on a machine you administer and cannot account for it, that is the more important finding.

All addresses below are RVAs in the analysed build. Where the session used a VA, it was `RVA + 0x140000000`. The vendor build's equivalents are in [Section 7](#7-the-patch).

## 1. The question and the string search

The starting question was: which string do I look for in IDA?

The feature is called `noforwards` in Telegram's protocol, so that was the first keyword. Searching the analysed build gives this `[file]`:

- ASCII `noforwards` gives three hits, all of them field labels of the TL text serializer: `noforwards: `, `noforwards_my_enabled: ` and `noforwards_peer_enabled: `.
- ASCII `no_forwards_toggle` gives one hit, in the admin-log serializer at `0x143778600`. Nothing else references it.
- ASCII `toggleNoForwards` gives one hit, the TL text serializer's label for the request.
- The UI phrases are absent from ASCII. In UTF-16, `Copying and forwarding is not allowed` appears three times and `Restrict saving content` once, all inside the packed built-in English language pack.
- `CHAT_FORWARDS_RESTRICTED` is a standalone UTF-16 literal, referenced from the RPC error dispatcher at `0x1436512EC`.
- `lng_` appears 13 times in ASCII. The obvious candidates, such as `lng_manage_peer_no_forwards`, are not among them.

The first function examined was the admin-log serializer. When an admin flips the switch, it writes `actor`, `action: "no_forwards_toggle"` and `new_value: "true"` or `"false"` `[ida]`. It records the setting. It does not enforce it.

The UI text does exist in the binary, but as one packed UTF-16 blob that no gate points into. The code fetches text by a 16-bit integer key. Inside `showCopyMediaRestriction` the four lookups are `mov edx, 1CEh` (462), `1CBh` (459), `1CDh` (461) and `1CAh` (458), each feeding a helper at `0x14267F138` that starts with `movzx ebx, dx` `[file]`. The log line `Lang Info: Loaded cached, keys: 12050` `[run]` says how many keys there are to choose from.

A string search therefore reaches the protocol layer and the language pack, and stops there. It cannot reach a gate, because a gate never names its text.

The lesson: in a localized application, find the string system before searching for strings. Here the answer to “which text?” is an integer.

## 2. Dead end: sweeping for the wire bit

The next hypothesis came from the TL schema: a channel carries `noforwards` in bit 27 of its `flags` field, so the gate must test `0x08000000`. The sweep in [Appendix C](#appendix-c-scripts) walks every operand IDA has defined and prints each instruction that uses that immediate.

The first pass ran before IDA had finished. It returned 109 hits: 47 `cmp`, 28 `mov`, 26 `test` and 8 `and`. After auto-analysis finished the list had grown to 137. Of those, 36 sat in Telegram's own code, 12 in bundled libraries and 89 in functions that referenced no path at all. Not one of the 137 is a `noforwards` gate.

The classification came from the assert strings described in Section 3. Each hit's enclosing function was tagged with the source paths it references: `TBuild\tdesktop\Telegram\` means Telegram's own code, `TBuild\Libraries\` means Qt, ffmpeg, opus, tg_owt or ANGLE. Three things went wrong on the way, and each is worth knowing:

- `ida_bytes.get_str_type` does not exist in this IDA version. Building an address-to-text map from `idautils.Strings()` instead works across 7.x and 9.x.
- Asserts under `Telegram\ThirdParty\` were bucketed as library code by a classifier that split on the word `Libraries`. Those are headers included by Telegram's own `.cpp` files. Bucket on the full path prefix.
- `idautils.Functions()` only sees functions IDA has already defined. The first sweep ran while IDA was still working. Full auto-analysis of this 255 MB binary took five to six hours. Call `ida_auto.auto_wait()` first.

So what does bit 27 mean, in the structures the sweep hit?

- `test qword ptr [reg+28h], 8000000h` reads `HistoryItem::_flags`, a 64-bit `MessageFlag`. Bit 27 there is `SendingFailed`. The source says so, and an assert next to one of these sites reads `"_flags & MessageFlag::SendingFailed"` `[src]` `[ida]`.
- `test dword ptr [reg+218h], 8000000h` reads the `UserData` flags at `+0x218`. Bit 27 there is `Forum`. This one is the offset plus the enum, not checked site by site `[guess]`.
- The `cmp reg, 8000000h` cluster between `0x14513xxxx` and `0x14532xxxx` is libavcodec validation, where the value is an unrelated constant. The classifier's own strings gave it away: `luma_log2_weight_denom %d is out of range` `[ida]`.

The gates never look at the wire bit. The deserializer rewrites it into Telegram's own flag enums, where it sits at a different position in every structure, as [Section 5](#5-one-flag-four-encodings) sets out. Sweeping for the wire bit was looking in the wrong structures at the wrong bits.

## 3. Oracles

With no usable strings, the names came from three things this build leaks on its own.

### 3.1 Assert messages, and the source map behind them

tdesktop's `Unexpected()` and `Assert()` calls leave three things in the binary: the message, the source file path, and the line number. The message follows a convention that includes the function's name.

The string that opened the media viewer sits at RVA `0x07517560`:

```
Unexpected: SavePhotoVideo in OverlayWidget::checkForSaveLoaded.
```

It has exactly one code reference, from `0x142840A14`, inside the function that starts at `0x142840918` `[file]`. So `sub_142840918` is `OverlayWidget::checkForSaveLoaded()`.

The line numbers are a source map. That call passes line 1705, and at tag `v7.3.3` line 1705 of `media/view/media_view_overlay_widget.cpp` is:

```cpp
Unexpected("SavePhotoVideo in OverlayWidget::checkForSaveLoaded.");
```

The `Assert(_stories != nullptr)` call inside `saveAs` passes line 3308, which at the same tag is exactly that statement `[src]`. Two for two. This is also how the analysed build was tied to the `v7.3.3` source.

The same function gave its own structure: a three-way dispatch on a member at `this+0x1158`, with 1 calling one function and 2 calling another.

```cpp
// v7.3.3 [src]
void OverlayWidget::checkForSaveLoaded() {
	if (_savePhotoVideoWhenLoaded == SavePhotoVideo::None) {
		return;
	} else if (!_photo
		|| !_photo->hasVideo()
		|| _photoMedia->videoContent(Data::PhotoSize::Large).isEmpty()) {
		return;
	} else if (_savePhotoVideoWhenLoaded == SavePhotoVideo::QuickSave) {
		_savePhotoVideoWhenLoaded = SavePhotoVideo::None;
		downloadMedia();
	} else if (_savePhotoVideoWhenLoaded == SavePhotoVideo::SaveAs) {
		_savePhotoVideoWhenLoaded = SavePhotoVideo::None;
		saveAs();
	} else {
		Unexpected("SavePhotoVideo in OverlayWidget::checkForSaveLoaded.");
	}
}
```

In the binary, case 2 calls `0x142858934` `[file]`. That address is `OverlayWidget::saveAs()`, found without touching a menu.

The vendor build strips the file paths and line numbers but keeps the messages, so the string still works there: the same text leads to `checkForSaveLoaded` at `0x278E8D1` `[file]`.

### 3.2 RTTI names that quote the enclosing function

MSVC names a lambda's type after the function it was declared in. Searching the analysed build for `saveAs@OverlayWidget` finds this in `.data` `[file]`:

```
.?AV?$guarded_wrap@AEBV?$not_null@PEAVRpWindow@Ui@@@gsl@@V<lambda_2>@?DF@??saveAs@OverlayWidget@View@Media@@AEAAXXZ@@crl@@
```

Read from the inside out: `<lambda_2>`, declared in `saveAs`, a private member of `OverlayWidget` in `View::Media`, taking `void` and returning `void`. There are 30,084 such `_Func_impl_no_alloc` names in the analysed build and 29,777 in the vendor build `[file]`. They are a second, independent way to name a function: search for a method name you suspect, and read the scope out of the type.

### 3.3 The TL text serializer

The debug dumper that pretty-prints raw MTP objects stores a label for every TL field. The label `'  noforwards: '` sits at RVA `0x083E2678` and is referenced from 13 dumper functions, the first of them `0x143CE8764` `[file]`, the one decompiled in the session `[ida]`. Its output text includes the wire position of each field, built from 56 fragments of the form `YES [ BY BIT 2 IN FIELD flags ]` `[file]`.

That gave the wire bit, 27, with the whole channel flag table around it. It was the right fact in the wrong place: it says what the server sends, not what the client tests.

## 4. The gate chain

Static, from the IDA session, with every edge and every byte re-read from the file afterwards.

### 4.1 `saveAs` asks twice

```c
// sub_142858934, OverlayWidget::saveAs(), entry, as Hex-Rays printed it [ida]
LOBYTE(a2) = 1;
result = sub_14285CED4(a1, a2);          // showCopyMediaRestriction(true)
if ( (_BYTE)result )
  return result;
result = sub_14284B08C(a1, 0);           // hasCopyMediaRestriction(false)
if ( (_BYTE)result )
{
  if ( !*(_QWORD *)(a1 + 2856) )         // _stories
    Assert("\"_stories != nullptr\"", "...media_view_overlay_widget.cpp", 3308);
  return sub_14285D958(a1);              // showPremiumDownloadPromo()
}
// ... file dialog
```

![IDA pseudocode of the entry of saveAs: the two restriction calls and the _stories assert](assets/ida_pseudocode_saveAs.png)

![Hex-Rays, the photo branch of saveAs: the file dialog call](assets/ida_pesudocode_save_branch.png)

### 4.2 The decision is two disjuncts

```c
// sub_14284B08C, OverlayWidget::hasCopyMediaRestriction(bool) [ida]
if (a1[357] && (v6 = sub_1427CCE10()) != 0) {      // _stories, then _stories->story()
  if (*(_QWORD *)sub_1417D4BEC(v6))                // story->call()
    return 1;
  return (a2 ? sub_1417D4CFC(v6) : sub_1417D4CB0(v6)) ^ 1;
}
v9 = a1[432];                                      // _history
if (v9 && !sub_1416C2CE4(*(_QWORD *)(*(_QWORD *)(a1 + 3456) + 800))   // !peer->allowsForwarding()
   || a1[459] && sub_141FC1374())                  // _message->forbidsSaving()
  return 1;
return 0;
```

```cpp
// v7.3.3 [src]
bool OverlayWidget::hasCopyMediaRestriction(bool skipPremiumCheck) const {
	if (const auto story = _stories ? _stories->story() : nullptr) {
		if (story->call()) {
			return true;
		}
		return skipPremiumCheck
			? !story->canDownloadIfPremium()
			: !story->canDownloadChecked();
	}
	return (_history && !_history->peer->allowsForwarding())
		|| (_message && _message->forbidsSaving());
}
```

![IDA graph view of hasCopyMediaRestriction, lower part: the allowsForwarding and forbidsSaving calls](assets/ida_cfg_restriction_2.png)

Statement for statement. For an ordinary restricted channel no story is open, so one expression decides: `!PeerData::allowsForwarding(_history->peer)`.

### 4.3 One dispatcher, three leaf tests

`sub_1416C2CE4` is `PeerData::allowsForwarding()`. It asks the peer's type and tail-jumps to the right implementation `[ida]`:

```asm
push  rbx
sub   rsp, 20h
mov   rbx, rcx
call  sub_1416C3090          ; asUser()
test  rax, rax
jz    short loc_1416C2D04
mov   rcx, rax
add   rsp, 20h
pop   rbx
jmp   sub_1417E4F6C          ; UserData::allowsForwarding
loc_1416C2D04:
mov   rcx, rbx
call  sub_1416C2FD8          ; asChannel()
test  rax, rax
jz    short loc_1416C2D1E
mov   rcx, rax
add   rsp, 20h
pop   rbx
jmp   sub_1415D0EF8          ; ChannelData::allowsForwarding
loc_1416C2D1E:
mov   rcx, rbx
call  sub_1416C3008          ; asChat()
test  rax, rax
jz    short loc_1416C2D38
mov   rcx, rax
add   rsp, 20h
pop   rbx
jmp   sub_14159A958          ; ChatData::allowsForwarding
loc_1416C2D38:
add   rsp, 20h
pop   rbx
retn
```

![IDA graph view of the dispatcher: three branches, each ending in a tail jump](assets/ida_cfg_peer_dispatch.png)

The type test is a single byte at `peer+0x0E`: 0 for a user, 1 for a basic group, 2 for a channel. `asUser()` is `xor eax,eax` / `cmp [rcx+0Eh],al` / `cmovz rax,rcx` / `ret`, and the other two compare against 1 and 2 `[file]`.

The three leaves, and the message-level getter. These are the bytes in the file `[file]`:

```asm
; ChannelData::allowsForwarding        RVA 0x15D0EF8
mov  eax, [rcx+1E8h]
shr  rax, 14h
not  al
and  al, 1
ret

; ChatData::allowsForwarding           RVA 0x159A958
mov  eax, [rcx+280h]
shr  eax, 8
not  al
and  al, 1
ret

; UserData::allowsForwarding           RVA 0x17E4F6C
mov  edx, [rcx+218h]
bt   edx, 1Dh
jb   restricted
bt   edx, 1Eh
jb   restricted
mov  al, 1
ret
restricted:
xor  al, al
ret

; HistoryItem::forbidsForward          RVA 0x1FC1368
mov  eax, [rcx+28h]
shr  rax, 11h
and  al, 1
ret
```

![The channel check in IDA: five instructions, one cross-reference from the dispatcher](assets/ida_disasm_hero.png)

```cpp
// v7.3.3 [src]
bool PeerData::allowsForwarding() const {
	if (const auto user = asUser()) {
		return user->allowsForwarding();
	} else if (const auto channel = asChannel()) {
		return channel->allowsForwarding();
	} else if (const auto chat = asChat()) {
		return chat->allowsForwarding();
	}
	return false;
}
bool ChannelData::allowsForwarding() const { return !(flags() & Flag::NoForwards); }
bool ChatData::allowsForwarding() const { return !(flags() & Flag::NoForwards); }
bool UserData::allowsForwarding() const {
	return !(flags() & Flag::NoForwardsMyEnabled)
		&& !(flags() & Flag::NoForwardsPeerEnabled);
}
bool HistoryItem::forbidsForward() const { return (_flags & MessageFlag::NoForwards); }
```

### 4.4 The message layer

`forbidsSaving()` has three disjuncts: the message's own `NoForwards` flag, a TTL on the media, and extended media on an invoice.

```cpp
// v7.3.3 [src]
bool HistoryItem::forbidsSaving() const {
	if (forbidsForward()) {
		return true;
	} else if (_media && _media->ttlSeconds()) {
		return true;
	} else if (const auto invoice = _media ? _media->invoice() : nullptr) {
		return HasExtendedMedia(*invoice);
	}
	return false;
}
```

In the binary `_media` is at `+0x60`, and the two virtual calls are vtable slots `+0x168` and `+0x60` `[ida]`. The vendor build inlines `forbidsForward` as `bt rax, 11h` on `[rcx+28h]` and `HasExtendedMedia` as `cmp [rax+78h], [rax+70h]` / `setne al` `[file]`.

One Hex-Rays detail: `sub_141FC1368()` appears with no argument. RCX still holds `this` at the call site, so the callee reads it without the caller writing it. It is not a thunk. It is a four-instruction bit getter.

### 4.5 The chain as a whole

```mermaid
flowchart TD
    menu["Right click in the media viewer"] --> saveAs["OverlayWidget::saveAs"]
    saveAs --> show["showCopyMediaRestriction"]
    show --> has{"hasCopyMediaRestriction"}
    has -- "a story is open" --> story["story call check, canDownload check"]
    has -- "peer check" --> peer{"PeerData::allowsForwarding"}
    has -- "message check" --> item{"HistoryItem::forbidsSaving"}
    item --> fwd["forbidsForward<br/>_flags bit 17"]
    peer -- "tag 0, user" --> user["UserData::allowsForwarding<br/>bits 29 and 30"]
    peer -- "tag 2, channel" --> chan["ChannelData::allowsForwarding<br/>bit 20"]
    peer -- "tag 1, basic group" --> chat["ChatData::allowsForwarding<br/>bit 8"]
    story -- "restricted" --> toast["Toast, text chosen by integer key<br/>saveAs returns"]
    peer -- "refuses" --> toast
    item -- "refuses" --> toast
    has -- "not restricted" --> dlg["File dialog"]
```

Direct `call` and `jmp` instructions that target each function's first byte, counted in the file `[file]`:

- `OverlayWidget::saveAs`, RVA `0x2858934`: 5. `checkForSaveLoaded` is one of them, and so is the function at `0x28446C8`.
- `OverlayWidget::showCopyMediaRestriction`, RVA `0x285CED4`: 2, namely `saveAs` and `0x2841E94`.
- `OverlayWidget::hasCopyMediaRestriction`, RVA `0x284B08C`: 5.
- `PeerData::allowsForwarding`, RVA `0x16C2CE4`: 16 functions.
- `ChannelData::allowsForwarding`, RVA `0x15D0EF8`: 1, the dispatcher, by tail `jmp`.
- `ChatData::allowsForwarding`, RVA `0x159A958`: 1, the dispatcher.
- `UserData::allowsForwarding`, RVA `0x17E4F6C`: 2. The dispatcher, and `0x34C1480`, which calls it directly.
- `HistoryItem::forbidsForward`, RVA `0x1FC1368`: 12.
- `HistoryItem::forbidsSaving`, RVA `0x1FC1374`: 11.

The leaf getters have no `.pdata` entry, which is normal for leaf functions and one reason a tool that only walks `.pdata` would miss them.

## 5. One flag, four encodings

The same rule is stored at a different bit position in every object, and none of those positions is the wire bit.

- A **channel** carries `noforwards:flags.27` on the wire, in `channel#7ad15240`. In the client it lands in the 64-bit `ChannelData` flags at `+0x488`, as bit 20, and `ChannelData::allowsForwarding` reads it.
- A **basic group** carries `noforwards:flags.25` in `chat#41cbf256`. In the client it is bit 8 of the `ChatData` flags at `+0x280`, read by `ChatData::allowsForwarding`.
- A **private chat** carries two flags in `userFull#b90c2afd`: `noforwards_my_enabled:flags2.23` and `noforwards_peer_enabled:flags2.24`. In the client they are bits 29 and 30 of the 32-bit `UserData` flags at `+0x218`, and either one is enough for `UserData::allowsForwarding` to refuse.
- A **message** carries `noforwards:flags.26` in `message#7600b9d3`. In the client it is bit 17 of `HistoryItem::_flags` at `+0x28`, read by `HistoryItem::forbidsForward`.
- A **story** carries `noforwards:flags.10` in `storyItem#16a4b93c`. I did not locate where the client stores that one. `hasCopyMediaRestriction` reaches it through the story checks.

The wire flags come from the TL schema at `v7.3.3` `[src]`, the client fields from the file `[file]`. The admin-side RPC is `messages.toggleNoForwards#b2081a35`. Its name is in the binary only as a serializer label.

This is the reason [Section 2](#2-dead-end-sweeping-for-the-wire-bit) failed. The sweep looked for bit 27 where Telegram stores its own enums, and the rule lives at bits 20, 8, 29 and 30, and 17 there. The wire bit 27 exists in the client only as text, in the serializer's labels.

## 6. Proof in the debugger

Static analysis said bit 20 of `[rcx+1E8h]` decides. The debugger was used to check that before trusting it.

**Getting a session.** The first launch under x64dbg ended during start-up with exit code 0: no exception, every DLL unloaded in order `[run]`. The likely cause is Telegram's single-instance hand-off to a copy already sitting in the tray `[guess]`. It was not root-caused. Closing every `Telegram.exe` first gave a normal session.

**Addressing.** ASLR moves the image on every launch, so breakpoints were built from the module base. In the session that produced the evidence, `0x7FF647DC0EF8 − 0x15D0EF8 = 0x7FF6467F0000`.

```
bp mod.base(telegram.exe)+0x15D0EF8
```

The function is consulted for every channel the client renders, so it fires immediately, including on unrestricted channels. That was useful: the first hit was a free control.

**Reading the bit.** x64dbg rejected `dword(...)` with `No such expression function`. The size-prefix form works:

```
; unrestricted channel
dword:[rcx+1E8] & 100000        ->  0

; restricted channel
dword:[rcx+1E8] & 100000        ->  100000
bytes at rcx+1E8                ->  00 00 10 00 00 00 00 00
```

![Restricted channel: the expression evaluates to 0x100000](assets/dbg_restricted_channel_expHex.png)

![Unrestricted channel: the same expression evaluates to 0](assets/dbg_non_restricted_Hex_0.png)

The two screenshots come from different launches, so the addresses in them differ. Each was computed the same way.

The whole 64-bit word is `0x00100000`: bit 20 and nothing else. A raw TL `flags` value for a channel would also carry its `broadcast` or `megagroup` bit, so `+0x488` is Telegram's own enum, as the source says.

**Walking the verdict.** Stepping through the function on the restricted channel `[run]`:

```
mov  eax, [rcx+1E8h]          RAX = 0x0000000000100000
shr  rax, 14h                 AL  = 01
not  al                       AL  = FE
and  al, 1                    AL  = 00
```

Zero means “does not allow forwarding”. That zero travels back up the chain in Section 4: `hasCopyMediaRestriction` returns 1, `showCopyMediaRestriction` shows a toast and returns 1, and `saveAs` returns before the file dialog.

![Paused one instruction in, RAX holding 0x100000](assets/dbg_restricted_channel_rax_0.png)

**Changing the verdict.** With the process paused, the first six bytes of the function were overwritten in memory:

```asm
00007FF647DC0EF8  B8 01000000     mov eax,1
00007FF647DC0EFD  C3              ret
00007FF647DC0EFE  48:C1E8 14      shr rax,14      ; unreachable
00007FF647DC0F02  F6D0            not al
00007FF647DC0F04  24 01           and al,1
00007FF647DC0F06  C3              ret
```

![The patched function in x64dbg](assets/dbg_patched.png)

**Result** `[run]`. Right-clicking a video in the restricted channel before the edit offered no **Save As** and no **Forward**, only the notice “Copying and forwarding is not allowed in this channel.” After the edit the same menu offered **Reply**, **Save As…**, **Copy Post Link**, **Forward** and **Report**.

![Before: no Save As, and the notice](assets/before_patch_save_as.png)

![After: Save As and Forward are offered](assets/after_patch_save_as.png)

**Save As…** opened the usual dialog with the type filter `video/mp4 (*.mp4 *.mp4v *.mpg4)` and wrote a 23,240,657-byte MP4 with SHA-256 `b5cd5f1ba5e1ce8332572a9ccf7e071b4e01b4f91e24076a68116dd6b9ffad92`.

![The save dialog](assets/save_as_video.png)

The edit was in memory only. The file on disk still has its original bytes at every gate `[file]`, so the proof of this section is a debugger session, not a patched executable.

## 7. The patch

One site was tested live. The rest is read from the file and from the source. Each entry says which is which.

### Analysed build (`db0c5208…`)

- **`ChannelData::allowsForwarding`.** RVA `0x15D0EF8`, file offset `0x15D02F8`. The original bytes are `8B 81 E8 01 00 00`, which is `mov eax,[rcx+1E8h]`. They become `B8 01 00 00 00 C3`, which is `mov eax,1; ret`. Channels are always allowed. **Runtime-tested.**
- **`ChatData::allowsForwarding`.** RVA `0x159A958`, file offset `0x1599D58`. Original `8B 81 80 02 00 00`. Replacement `B0 01 C3`, which is `mov al,1; ret`. Basic groups are always allowed. Static only.
- **`UserData::allowsForwarding`.** RVA `0x17E4F6C`, file offset `0x17E436C`. Original `8B 91 18 02 00 00`. Replacement `B0 01 C3`. Private chats are always allowed. Static only.
- **`PeerData::allowsForwarding`, the dispatcher.** RVA `0x16C2CE4`, file offset `0x16C20E4`. Original `40 53 48`. Replacement `B0 01 C3`. Every peer type, for callers that go through the dispatcher. Static only.
- **`HistoryItem::forbidsForward`.** RVA `0x1FC1368`, file offset `0x1FC0768`. Original `8B 41 28`. Replacement `31 C0 C3`, which is `xor eax,eax; ret`. Messages are never flagged. Static only.

The first entry is the edit that was made in the debugger and produced the Save As. It was enough for the channel in the test.

Two notes on the rest:

- The dispatcher has a caller that bypasses it. `UserData::allowsForwarding` is called directly by the function at `0x34C1480` as well as by the dispatcher `[file]`. Patching the dispatcher alone would miss that path.
- `HistoryItem::forbidsSaving` (`0x1FC1374`) is deliberately absent. A plan drawn up during the session listed it with `xor eax,eax; ret`. That would also disable the two other things it guards, TTL media and paid media, which have nothing to do with this feature. `forbidsForward` is the precise message-level patch.

### Vendor build (`cee6f5f0…`)

The vendor's `Release` build inlines the leaves. `PeerData::allowsForwarding` is one 106-byte function with all three type tests and all three bit tests inline `[file]`:

```asm
; RVA 0x1675EA0, PeerData::allowsForwarding, vendor build
movzx r8d, byte ptr [rcx+0Eh]     ; peer type
xor   eax, eax
test  r8b, r8b
mov   rdx, rcx
mov   ecx, eax
cmovz rcx, rdx                   ; asUser()
test  rcx, rcx
jz    channel
mov   ecx, [rcx+218h]             ; UserData flags
bt    ecx, 1Dh                    ; NoForwardsMyEnabled
jb    no
bt    ecx, 1Eh                    ; NoForwardsPeerEnabled
jb    no
mov   al, 1
ret
channel:
cmp   r8b, 2
mov   rcx, rax
cmovz rcx, rdx                   ; asChannel()
test  rcx, rcx
jz    chat
mov   eax, [rcx+1E8h]             ; ChannelData flags
shr   rax, 14h
not   al
and   al, 1
ret
chat:
cmp   r8b, 1
cmovz rax, rdx                   ; asChat()
test  rax, rax
jz    no
mov   eax, [rax+280h]             ; ChatData flags
shr   eax, 8
not   al
and   al, 1
ret
no:
xor   eax, eax
ret
```

Two patch points follow from that, both static only:

- **`PeerData::allowsForwarding`.** RVA `0x1675EA0`. The original bytes are `44 0F B6`, the start of `movzx r8d, byte ptr [rcx+0Eh]`. They become `B0 01 C3`. Every peer type is always allowed.
- **`HistoryItem::forbidsSaving`, the `NoForwards` branch.** RVA `0x1F04E71`. The original bytes are `72 44`, the `jb` that follows `bt rax, 11h`. They become `90 90`. That branch is never taken, and the TTL and paid-media checks are untouched.

`HistoryItem::forbidsSaving` is at `0x1F04E60` in the vendor build, with `forbidsForward` inlined as `bt rax, 11h`. Same field, same bit.

### Script

`patch_noforwards.py` applies the peer-level patch to a copy. It keys on the SHA-256 of the whole file and checks the bytes at each site, so it refuses any other build and a file that is already patched. It was run against copies of both builds; neither original was touched.

```python
#!/usr/bin/env python3
"""Patch a COPY of Telegram.exe so the client-side noforwards checks always allow.

usage: python patch_noforwards.py <copy-of-Telegram.exe> [--all]

Default: the peer-level check only (the one runtime-tested site on the analysed
build; its one-function equivalent on the vendor build). --all adds the remaining
peer types and the message-level check. Refuses any file whose SHA-256 is not
listed below, or whose bytes at a site are not the expected originals.
"""
import hashlib, struct, sys

# build sha256 -> [(rva, expected leading original bytes, replacement, what), ...]
PEER = {
    # 7.3.3 MinSizeRel build analysed in the write-up (unsigned)
    "db0c5208cdfe00732fc96e4092410c7909f777113d80c82e035d7b5cd748dc94": [
        (0x15D0EF8, "8B81E8010000", "B801000000C3",
         "ChannelData::allowsForwarding -> true (runtime-tested)")],
    # vendor release 7.3.3 (signed)
    "cee6f5f0e1f9556e827fb65c9eb422dbee3eca7b7723a29d6f1502756e6ca666": [
        (0x1675EA0, "440FB6", "B001C3",
         "PeerData::allowsForwarding -> true, all peer types (static only)")],
}
EXTRA = {
    "db0c5208cdfe00732fc96e4092410c7909f777113d80c82e035d7b5cd748dc94": [
        (0x159A958, "8B8180020000", "B001C3", "ChatData::allowsForwarding -> true (static only)"),
        (0x17E4F6C, "8B9118020000", "B001C3", "UserData::allowsForwarding -> true (static only)"),
        (0x16C2CE4, "40534883EC20", "B001C3", "PeerData::allowsForwarding dispatcher -> true (static only)"),
        (0x1FC1368, "8B4128", "31C0C3", "HistoryItem::forbidsForward -> false (static only)")],
    "cee6f5f0e1f9556e827fb65c9eb422dbee3eca7b7723a29d6f1502756e6ca666": [
        (0x1F04E71, "7244", "9090",
         "HistoryItem::forbidsSaving: never take the NoForwards branch (static only)")],
}

path, everything = sys.argv[1], "--all" in sys.argv
data = bytearray(open(path, "rb").read())
digest = hashlib.sha256(data).hexdigest()
if digest not in PEER:
    sys.exit("unknown build (sha256 %s), not patching" % digest)
patches = PEER[digest] + (EXTRA[digest] if everything else [])

pe = struct.unpack_from("<I", data, 0x3C)[0]
count = struct.unpack_from("<H", data, pe + 6)[0]
opt = struct.unpack_from("<H", data, pe + 20)[0]
sections = [struct.unpack_from("<IIII", data, pe + 24 + opt + 40 * i + 8) for i in range(count)]

def file_offset(rva):
    for vsz, va, rsz, rptr in sections:
        if va <= rva < va + max(vsz, rsz):
            return rptr + rva - va
    sys.exit("no section for RVA %08X" % rva)

for rva, original, patch, what in patches:
    off = file_offset(rva)
    if data[off:off + len(bytes.fromhex(original))] != bytes.fromhex(original):
        sys.exit("unexpected bytes at RVA %08X, not patching" % rva)
    data[off:off + len(bytes.fromhex(patch))] = bytes.fromhex(patch)
    print("RVA %08X (file %08X): %s" % (rva, off, what))

open(path, "wb").write(data)
```

### What to expect from a patched copy

- Auto-update replaces `Telegram.exe`. It already did once here: the folder still says 7.2.9.
- Patching the vendor build removes its signature. The analysed build has none to begin with.
- Everything the client merely *asks permission for* is opened: saving media that is already on the disk. Everything that needs the server to *create* something is not.

## 8. The wall: forwarding

With the patch in place, **Forward** is offered in the restricted channel. Choosing Saved Messages did nothing visible: the dialog closed, no message appeared, and no error was shown `[run]`.

The client's log accounts for each attempt `[run]`:

```
[2026.11.22 22:49:29] RPC Error: request 298 got fail with code 400, error CHAT_FORWARDS_RESTRICTED
[2026.11.22 22:51:11] RPC Error: request 454 got fail with code 400, error CHAT_FORWARDS_RESTRICTED
[2026.11.22 23:02:21] RPC Error: request 560 got fail with code 400, error CHAT_FORWARDS_RESTRICTED
```

![log.txt with the three rejections among unrelated PEER_ID_INVALID errors](assets/log_error_400.png)

Debug logging had been switched on before the third attempt, so that one is on disk down to the wire format `[file]`:

```
[23:02:21.133] (dc:1_main) [r560] msg_id 0 -> <redacted>          request 560 leaves
      body: { messages_forwardMessages ...
[23:02:21.404] (dc:1_main) Recv: { ... rpc_result
      result: { rpc_error
        error_code: 400 [INT],
        error_message: "CHAT_FORWARDS_RESTRICTED" [STRING],
[23:02:21.405] RPC Info: error received, code 400, type CHAT_FORWARDS_RESTRICTED, description:  (mtp_instance.cpp : 25)
[23:02:21.405] RPC Error: request 560 got fail with code 400, error CHAT_FORWARDS_RESTRICTED
[23:02:21.455] MTP Info: unregistering request 560. (mtp_instance.cpp : 25)
```

271 ms from request to refusal. These lines are written at the default verbosity, with `debug mode: [FALSE]`, so reproducing the boundary needs no debugger: open `log.txt` and search for `FORWARDS_RESTRICTED`.

Nothing about a forward lives in the binary for a patch to change. The new message exists only if the server creates it, and the server checks the source channel's own setting.

The silence is a side effect of the patch. The stock client never sends this request, because its own gate stops the click first. The patched client sends it, and the error handler has nothing to show for a case the UI was not supposed to reach.

What was tried after the patch:

- Save As on a video in the restricted channel works. The file was written `[run]`.
- Forward to Saved Messages sends the request. The server refuses, nothing is created, and nothing is shown. Three attempts `[run]`.
- Copy, drag out, quick save and text selection were not tried.
- Basic groups, private chats and the message-level flag were not tried.

## 9. Rejected hypotheses

Each of these was wrong, and most of them left something useful behind.

1. **Search the UI strings or the `lng_…` key names.** The key names are not in the binary. The text is one packed blob that no gate references. Gates pass an integer key. What it left: know the string system first.
2. **The first hit is the gate.** `no_forwards_toggle` belongs to the admin-log serializer. It records the setting. What it left: a clear idea of what the setting is.
3. **The gate tests wire bit 27.** 137 hits, no gates. The client keeps the rule in its own enums at bits 20, 8, 29 and 30, and 17. What it left: the classifier, and a name for what bit 27 does mean.
4. **`cmp reg, 8000000h` is a 128 MiB size check.** It is library code, libavcodec validation, tagged by its own strings. What it left: nothing. It was noise.
5. **`[reg+28h]` holds peer flags.** It is `HistoryItem::_flags`. Peer flags live at `+0x488`, `+0x280` and `+0x218`. What it left: a ten-site patch list was dropped before it was applied.
6. **The UI strings are not in the binary at all.** They are, as UTF-16 in the language pack. That conclusion was drawn without running the search. What it left: check, then conclude.
7. **`CHAT_FORWARDS_RESTRICTED` can be found and followed to the handler.** True, as a UTF-16 literal. It was not exercised in the session. The dispatcher is at `0x1436512EC` `[file]`.
8. **The `saved_messages` xref is a gate.** It is a local chat-list cache, TgDB. Its rows have no flags column `[ida]`. What it left: the guess that nothing re-arms the restriction from disk `[guess]`.
9. **The folder name is the version.** The folder said 7.2.9. The file was 7.3.3, and not the vendor's. See [Section 0](#0-which-binary).

## 10. Limits and open questions

- **One gate was run.** `ChannelData::allowsForwarding` was verified in the debugger on one restricted channel and one unrestricted one. The chat, user and message layers, and every patch entry marked “static only”, were read from the file and matched to the source, but never executed patched.
- **One operation was exercised.** Save As on one video. Copy, drag, quick save and text selection were not tried. The patch removes the check they share, which is a reason to expect them to work. It is not a result.
- **The toast keys are named by structure.** 462, 459, 458 and 461 line up with `lng_error_nocopy_story`, `_channel`, `_group` and `_user` in the source. The key-to-name mapping was not confirmed against the language pack `[guess]`.
- **Stories were not reversed.** `hasCopyMediaRestriction` takes a different path when a story is open. It was read, not tested.
- **The exit code 0 on first launch is unexplained** beyond the single-instance guess.
- **The analysed build is of unknown provenance.** Its hash pins every address here. Readers on the vendor build have the vendor part of [Section 7](#7-the-patch), which is static only.
- **The sweep's untagged hits were not resolved one by one.** 89 of 137. The conclusion that none is a gate rests on the gates having been found by another route, with the file and the debugger in agreement.
- **Server behaviour was observed for one RPC.** `messages.forwardMessages` from one channel. Other server-side refusals may exist.

## Reproducing it

The environment, in one place:

- OS: Windows 10.0.19045
- Target: the analysed build, SHA-256 `db0c5208…`. See Section 0.
- Source reference: `telegramdesktop/tdesktop`, tag `v7.3.3`
- IDA: IDA Pro 9.3 (`ida.exe` 9.3.26.0213)
- Debugger: x64dbg snapshot `2026-05-27`, title bar “May 27 2026 (TitanEngine)”
- Reference for the vendor build: `td-portable-win-x64-7.3.3.zip`, SHA-256 `cee6f5f0…`

The steps:

1. Hash the binary. Not the folder name and not the version resource. The file.
2. In IDA, let auto-analysis finish (`ida_auto.auto_wait()`). It took five to six hours here.
3. Find `checkForSaveLoaded` by its `Unexpected:` string ([Section 3](#3-oracles)), or jump to the RVAs in [Appendix A](#appendix-a-address-map).
4. Close every `Telegram.exe`, including the tray, then launch under x64dbg.
5. `bp mod.base(telegram.exe)+0x15D0EF8`. Open a channel. Evaluate `dword:[rcx+1E8] & 100000` on a restricted and an unrestricted one.
6. To try the patch, run the script from [Section 7](#7-the-patch) on a copy. Not on the only copy.

## Appendix A. Address map

Analysed build, `db0c5208…`. VA = `0x140000000 + RVA`. For `.text` and `.rdata` in this build, file offset = RVA − `0xC00`.

The media viewer:

- `0x142858934`, RVA `0x2858934`: `OverlayWidget::saveAs`. Named by the RTTI lambda name, the assert neighbourhood, and its call from `checkForSaveLoaded`.
- `0x14285CED4`, RVA `0x285CED4`: `OverlayWidget::showCopyMediaRestriction`. The first callee of `saveAs`, with the source shape.
- `0x14284B08C`, RVA `0x284B08C`: `OverlayWidget::hasCopyMediaRestriction`. Called by both, with two disjuncts that match the source.
- `0x14285D958`, RVA `0x285D958`: `OverlayWidget::showPremiumDownloadPromo`. The third callee of `saveAs`.
- `0x142840918`, RVA `0x2840918`: `OverlayWidget::checkForSaveLoaded`. The `Unexpected:` string, line 1705.

The peer layer:

- `0x1416C2CE4`, RVA `0x16C2CE4`: `PeerData::allowsForwarding`. The three-way dispatch, with the source shape.
- `0x1416C3090`, `0x1416C2FD8` and `0x1416C3008` (RVA `0x16C3090`, `0x16C2FD8`, `0x16C3008`): `PeerData::asUser`, `asChannel`, `asChat`. The tag byte test.
- `0x1416C548C`, RVA `0x16C548C`: `PeerData::isBroadcast`. It calls `asChannel`, then reads `+0x488` `[guess]`.
- `0x1415D0EF8`, RVA `0x15D0EF8`: `ChannelData::allowsForwarding`. Bit 20 at `+0x488`, confirmed at runtime.
- `0x14159A958`, RVA `0x159A958`: `ChatData::allowsForwarding`. Bit 8 at `+0x280`.
- `0x1417E4F6C`, RVA `0x17E4F6C`: `UserData::allowsForwarding`. Bits 29 and 30 at `+0x218`.

The message layer:

- `0x141FC1368`, RVA `0x1FC1368`: `HistoryItem::forbidsForward`. Bit 17 at `+0x28`.
- `0x141FC1374`, RVA `0x1FC1374`: `HistoryItem::forbidsSaving`. Three disjuncts, with the source shape.
- `0x14168C74C`, RVA `0x168C74C`: `HasExtendedMedia`. Known by its position in `forbidsSaving` `[guess]`.

The story path, inside `hasCopyMediaRestriction`:

- `0x1427CCE10`, RVA `0x27CCE10`: `_stories->story()`. Known by its position in the decompile `[guess]`.
- `0x1417D4BEC`, `0x1417D4CFC` and `0x1417D4CB0` (RVA `0x17D4BEC`, `0x17D4CFC`, `0x17D4CB0`): the story checks, `call()` and the two `canDownload…` variants. Also by position `[guess]`.

Everything else that was named:

- `0x14267F138`, RVA `0x267F138`: the string lookup by 16-bit key. It starts with `movzx ebx, dx`, and the call sites pass 462 and friends.
- `0x143778600`, RVA `0x3778600`: the admin-log serializer that writes `no_forwards_toggle`. Found by its string.
- `0x143CE8764`, RVA `0x3CE8764`: the TL text serializer for `channel`. Found by the `'  noforwards: '` label.
- `0x1436512EC`, RVA `0x36512EC`: the RPC error dispatcher. Found by the `CHAT_FORWARDS_RESTRICTED` literal.

## Appendix B. Struct map

What was recovered of each structure:

- `PeerData`, `+0x0E`: the type tag. 0 for a user, 1 for a basic group, 2 for a channel `[file]`.
- `ChannelData`, `+0x488`: flags, a 64-bit `ChannelDataFlag`. Bit 20 is `NoForwards` `[file]` `[run]` `[src]`.
- `ChatData`, `+0x280`: flags. Bit 8 is `NoForwards` `[file]` `[src]`.
- `UserData`, `+0x218`: flags, a 32-bit `UserDataFlag`. Bit 29 is `NoForwardsMyEnabled` and bit 30 is `NoForwardsPeerEnabled` `[file]` `[src]`.
- `History`, `+0x320`: `peer` `[ida]`.
- `HistoryItem`, `+0x28`: `_flags`, a 64-bit `MessageFlag`. Bit 17 is `NoForwards` and bit 27 is `SendingFailed` `[file]` `[src]`.
- `HistoryItem`, `+0x60`: `_media`. Its vtable slot `+0x168` is `ttlSeconds()` and slot `+0x60` is `invoice()` `[ida]` `[file]`.
- `OverlayWidget`, `+0xA0` and `+0xA8`: `_document` and `_photo` `[guess]`.
- `OverlayWidget`, `+0xB28`: `_stories` `[ida]` `[src]`.
- `OverlayWidget`, `+0xD80`: `_history` `[ida]` `[src]`.
- `OverlayWidget`, `+0xE58`: `_message` `[ida]` `[src]`.
- `OverlayWidget`, `+0x1158`: `_savePhotoVideoWhenLoaded`. 0 is none, 1 is quick save, 2 is save as `[ida]` `[src]` `[file]`.

## Appendix C. Scripts

### C.1 Sweep for an immediate operand

The first pass, as run in the session. `auto_wait()` was added afterwards; running without it is how the first list came back short.

```python
import idautils, idc, ida_auto

ida_auto.auto_wait()

IMM = 0x08000000          # the wire bit; also try 0x04000000 and 0x02000000

for f in idautils.Functions():
    ea, end = f, idc.find_func_end(f)
    while ea != idc.BADADDR and ea < end:
        for n in (0, 1):
            if (idc.get_operand_type(ea, n) == 5
                    and (idc.get_operand_value(ea, n) & 0xFFFFFFFF) == IMM):
                print(hex(ea), idc.generate_disasm_line(ea, 0))
                break
        ea = idc.next_head(ea, end)
```

### C.2 Classify each hit by the source paths its function references

Third revision. The first used `ida_bytes.get_str_type`, which this IDA does not have. The second split on `Libraries` and mislabelled `ThirdParty` asserts.

```python
import idautils, idc

STRMAP = {}
for s in idautils.Strings():
    try:
        STRMAP[s.ea] = str(s)
    except Exception:
        pass

def classify(path):
    u = path.replace("/", "\\")
    if "TBuild\\tdesktop\\Telegram\\" in u:
        return "OWN", u.split("Telegram\\")[-1][:44]
    if "TBuild\\Libraries" in u:
        return "LIB", u.split("win64\\")[-1][:24]
    return None, None

_cache = {}
def src_tag(f):
    if f in _cache:
        return _cache[f]
    own, lib = set(), set()
    for ea in idautils.FuncItems(f):
        for ref in idautils.DataRefsFrom(ea):
            t = STRMAP.get(ref)
            if not t or "TBuild" not in t:
                continue
            b, tail = classify(t)
            if b == "OWN":
                own.add(tail)
            elif b == "LIB":
                lib.add(tail)
    _cache[f] = (own, lib)
    return _cache[f]

hits = []
for f in idautils.Functions():
    for ea in idautils.FuncItems(f):
        for n in (0, 1):
            if (idc.get_operand_type(ea, n) == 5
                    and (idc.get_operand_value(ea, n) & 0xFFFFFFFF) == 0x08000000):
                hits.append((ea, f, idc.print_insn_mnem(ea)))

for ea, f, m in sorted(hits):
    own, lib = src_tag(f)
    tag = ("OWN:" + ",".join(sorted(own))) if own else ""
    if lib:
        tag += (" LIB:" if tag else "LIB:") + ",".join(sorted(lib)[:2])
    print("%-14s %-5s %s" % (hex(ea), m, tag or "?"))
```

### C.3 Patch script

See [Section 7](#7-the-patch).

### C.4 Debugger recipe

```
bp mod.base(telegram.exe)+0x15D0EF8          ; ChannelData::allowsForwarding
dword:[rcx+1E8] & 100000                     ; bit 20: 0 allowed, 100000 restricted
dword:[rcx+1E8]                              ; the whole flag word
```

Close every `Telegram.exe` first, tray included. Recompute the address on every launch.

## Appendix D. Figure index

All files are in `assets/`.

From IDA:

- `ida_disasm_hero.png`: `sub_1415D0EF8` in the linear view, the five instructions, typed `bool __fastcall`, with its single cross-reference from the dispatcher. Section 4.3.
- `ida_cfg_peer_dispatch.png`: graph view of `sub_1416C2CE4`, three branches, each ending in a tail jump. Section 4.3.
- `ida_pseudocode_saveAs.png`: Hex-Rays, lines 153 to 171 of `saveAs`, the two gate calls and the `_stories` assert. Section 4.1.
- `ida_pesudocode_save_branch.png`: Hex-Rays, the photo branch of `saveAs`, with `.jpg`, `photo` and the file dialog call. Section 4.1.
- `ida_cfg_restriction_2.png`: graph view of `sub_14284B08C`, lower part, the `allowsForwarding` and `forbidsSaving` calls. Section 4.2.
- `ida_cfg_restriction.png`: graph view of `sub_14284B08C`, upper part, the `_stories` test. Not embedded.
- `ida_cfg_Userdata.png`: <!-- caption to confirm before publishing --> not embedded.
- `ida_disasm_ChatData.png`: <!-- caption to confirm before publishing --> not embedded.
- `ida_string_search.png`: <!-- caption to confirm before publishing --> not embedded.

From x64dbg:

- `dbg_non_restricted_Hex_0.png`: an unrestricted channel, where `dword:[rcx+1E8] & 100000` is 0. Section 6.
- `dbg_restricted_channel_expHex.png`: a restricted channel, where the same expression is `0x100000`. Section 6.
- `dbg_restricted_channel_rax_0.png`: the restricted channel, paused after the load, `RAX` holding `0x100000`. Section 6.
- `dbg_patched.png`: `mov eax,1; ret` written over the function, the original instructions left below as dead code. Section 6.

The result:

- `before_patch_save_as.png`: the context menu before, with no Save As and the notice. Section 6.
- `after_patch_save_as.png`: the context menu after, with Save As and Forward offered. Section 6.
- `save_as_completed.png`: the context menu after a completed save, with Show in Folder and Save As. Not embedded.
- `save_as_video.png`: the save dialog, with the `video/mp4` type filter. Section 6.
- `log_error_400.png`: `log.txt`, three `CHAT_FORWARDS_RESTRICTED` lines among unrelated `PEER_ID_INVALID` errors. Section 8.

The saved video is kept out of the published set. It is third-party content from the restricted channel; its size and hash are in Section 6.

## Appendix E. Follow-up: the 7.5.x overlay gate

The body of this write-up is a case study of one 7.3.3 build. By the time 7.5.3 shipped the client had stopped exposing per-class `allowsForwarding` leaves as separate functions, and the media viewer had grown a two-call entry that owns the save-path decision. The derivation discipline is unchanged — oracle strings, source map, gate chain — only the chain differs. The records live in [`registry/*.json`](../registry/); those files are canon and this appendix summarises what they say.

### E.1 Why it moved

Vendor `Release` builds from the 7.5.x line inline `ChannelData::allowsForwarding`, `ChatData::allowsForwarding` and `UserData::allowsForwarding` into one `PeerData::allowsForwarding` dispatcher that branches on the peer tag at `+0x0E`. The per-class leaves still exist in source — `data/data_channel.cpp:783`, `data/data_chat.cpp:67`, `data/data_user.cpp:760` — but they do not appear as standalone functions in the binary. The dispatcher's shape is distinctive: `movzx r8d, [rcx+0Eh]` followed by `cmovz`s, and three branches whose leaves each return `al = 1` for the "allowed" case. The leaf layout matches the source line for line.

Separately, the media viewer's save-path decision moved out of `saveAs` and into a two-call entry:

```cpp
// media/view/media_view_overlay_widget.cpp:1475-1503 in 7.5.4 (stable since 7.5.x)
bool OverlayWidget::hasCopyMediaRestriction(bool skipPremiumCheck) const { … }
bool OverlayWidget::showCopyMediaRestriction(bool skipPremiumCheck) {
    if (!hasCopyMediaRestriction(skipPremiumCheck)) return false;
    else if (_stories) uiShow()->showToast(tr::lng_error_nocopy_story(tr::now));
    else if (_history) uiShow()->showToast(_history->peer->isBroadcast() ? …);
    return true;
}
```

`saveAs` now calls both (`showCopyMediaRestriction(true)` then `hasCopyMediaRestriction()`) and bails on either, so the overlay's save path has one cheap gate to short-circuit: patch `hasCopyMediaRestriction` to `xor al,al ; ret` and every overlay caller — `saveAs`, `downloadMedia`, `computeSaveButtonVisible`, every context-menu copy/save item — sees "not restricted".

A third site shows up only in 7.5.x: `OverlayWidget::applyScreenshotProtection` calls `Platform::SetWindowScreenshotProtection`, which was inlined into the overlay's own code. The Windows inlined body reduces to a `jnz` that selects between the `WDA_NONE` disable path and the `WDA_EXCLUDEFROMCAPTURE`/`WDA_MONITOR` enable path; NOPing the two-byte `jnz` forces the function through the disable path on every call. Side effect: also neutralises the screenshot block for screen-recording-sensitive stories and the SMTC thumbnail suppressor.

### E.2 Build records

Both records are vendor Release, x64, signed by Telegram FZ-LLC with the GlobalSign EV cert thumbprint `C8CB11E5352916312801039AEDC5F9E8C78E48D8`. The ram_patcher identifies the build from the on-disk SHA-256; `--force` keys on `TimeDateStamp` + `SizeOfImage` instead.

| Build | SHA-256 | Size | TimeDateStamp | SizeOfImage | Status | Source tag |
|---|---|---|---|---|---|---|
| 7.5.3 | `fce5bf728d920b570e449a398230bd032ca80f4ce1d2ac63d5da301fbb85c483` | 267,890,728 B | `0x6B1AD430` | `0x10536000` | sites_approved | `v7.5.2` (closest; live leads by one patch) |
| 7.5.4 | `0ac56ab05ede2864853c68db824f3b4b40a4a25e2e96d6ea37f1abe1e54d03bd` | 268,992,552 B | `0x6B29ADCA` | `0x10644000` | **verified** (2026-12-25) | `v7.5.4` (exact match) |

### E.3 The 7.5.x gate chain

Anchor-on-string works the same way it did in 7.3.3 — the overlay still carries the assert `Unexpected: SavePhotoVideo in OverlayWidget::checkForSaveLoaded.`, and its single xref lands on `checkForSaveLoaded`, whose two branches call `downloadMedia` (case 1) and `saveAs` (case 2). From `saveAs` the chain is:

```
saveAs
 ├─ showCopyMediaRestriction(true)   ← wraps hasCopyMediaRestriction + the toast
 │   └─ hasCopyMediaRestriction(dl)  ← the real decision gate
 │       ├─ _stories→story() path     (not patched here)
 │       ├─ _history→peer→allowsForwarding()      → PeerData::allowsForwarding
 │       ├─ _message→forbidsSaving()              → HistoryItem::forbidsSaving
 │       └─ _screenshotProtected                   → applyScreenshotProtection
 ├─ hasCopyMediaRestriction()         ← second call for the premium-promo branch
 └─ showPremiumDownloadPromo()        (only reached on the story path)
```

`PeerData::allowsForwarding` is the dispatcher with the three per-class tests inlined. `HistoryItem::forbidsSaving` keeps its 7.3.3 shape: `bt rax, 11h` on `_flags+0x28` is the `NoForwards` branch; the function also guards TTL media and paid-media saves, which is the accepted-tradeoff cost of patching it wholesale.

### E.4 Address map

Analysed per-record; VA = `0x140000000 + RVA` in both builds. The ram_patcher's `--check` reads bytes at these RVAs from the mapped image and compares them to the record's `orig`. Byte sequences are byte-identical between 7.5.3 and 7.5.4 for the first four sites; site 5 differs only in two IAT `rel32` displacements (same two-byte `75 0E` patch target).

**7.5.3** (`fce5bf72…c483`):

| Set | RVA | Function | Patch | Effect |
|---|---|---|---|---|
| default | `0x02C30ED0` | `OverlayWidget::hasCopyMediaRestriction` | `32 C0 C3` | overlay treats every media as unrestricted |
| `--all` | `0x02C30FF0` | `OverlayWidget::showCopyMediaRestriction` | `32 C0 C3` | toast suppressed; redundant with site 1, kept for OPSEC against direct callers |
| default | `0x01977260` | `PeerData::allowsForwarding` (dispatcher) | `B0 01 C3` | peer always allows forwarding for chat-view callers |
| default | `0x0237B8F0` | `HistoryItem::forbidsSaving` | `32 C0 C3` | message always allows saving |
| default | `0x02C28E52` | `OverlayWidget::applyScreenshotProtection` (skip enable branch) | `90 90` | NOPs the `jnz` that picks the enable path |

**7.5.4** (`0ac56ab0…03bd`):

| Set | RVA | Function | Patch | Effect |
|---|---|---|---|---|
| default | `0x02CB1930` | `OverlayWidget::hasCopyMediaRestriction` | `32 C0 C3` | same as 7.5.3 |
| `--all` | `0x02CB1A50` | `OverlayWidget::showCopyMediaRestriction` | `32 C0 C3` | same as 7.5.3 |
| default | `0x019C0CF0` | `PeerData::allowsForwarding` (dispatcher) | `B0 01 C3` | same as 7.5.3 |
| default | `0x023E6470` | `HistoryItem::forbidsSaving` | `32 C0 C3` | same as 7.5.3 |
| default | `0x02CA98B2` | `OverlayWidget::applyScreenshotProtection` (skip enable branch) | `90 90` | same as 7.5.3 |

Every `orig` prefix is prologue bytes clamped to an instruction boundary dumpbin reports (37, 41, 45, 46, 31 bytes respectively); the engine's `PATCH_ORIG_MAX` is 128 and these functions are 95–701 bytes, so the prefix is an opt-in partial signature, tagged in the record `name` with `(entry)` / `(peer dispatcher)` / `(skip enable branch)` so `scripts/verify_sites.py` recognises it as partial and holds it to the boundary rule instead of the "whole function ends in ret" rule.

### E.5 Verification — 7.5.4 live `--check`

Status `verified` on 2026-12-25. `tg_noforwards_patch --check --all --pid <N>` opened two live 7.5.4 processes with `OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ)`, walked `K32EnumProcessModules` + `K32GetModuleInformation` to the main module, read the PE header, hashed the on-disk image, looked up the record, and `ReadProcessMemory`'d every site:

| PID | Image | ASLR base | Workdir | Result |
|---|---|---|---|---|
| 29608 | `Telegram_7.5.4.exe` | `0x7FF6BBCA0000` | throwaway `-workdir` (sidesteps the single-instance mutex) | 5/5 `original`, nothing written |
| 27380 | `Telegram.exe` | `0x7FF6D3860000` | an install auto-updated from 7.5.3 | 5/5 `original`, nothing written |

Same `sha256 0ac56ab0…03bd`, same `SizeOfImage 0x10644000`, different ASLR base, different workdir, different filesystem path, different PID. The mapped bytes at every RVA match the record's `orig` byte-for-byte — same evidence `--check` produces for the file, now from `ReadProcessMemory` instead of a `read()`. The record's `verified` block cites both runs; the complete output is in `ram_patcher/work/check_754.log`.

`verify_sites.py` across all four Telegram inputs (7.3.3 MinSizeRel, 7.3.3 vendor, 7.5.3, 7.5.4) still reports `every site matches its binary` — on-disk match for every site in every record. The 7.5.3 record remains `sites_approved`; its `--check` upgrade requires a live 7.5.3 process, which this session did not have (the vendor install had already auto-updated to 7.5.4).

### E.6 What did not change

- **Forwarding is still a server refusal.** The 7.3.3 result in [Section 8](#8-the-wall-forwarding) applies verbatim: the patched client sends `messages.forwardMessages`, the server answers `400 CHAT_FORWARDS_RESTRICTED`, and the UI has nothing to show. No client patch touches that.
- **The patch does not persist.** Restarting Telegram puts the original code back; the file is never written. Run the tool again. Telegram's auto-updater can also replace the binary under you — a `Telegram.exe` that was 7.5.3 on day one can be 7.5.4 the next, same filesystem path, same PID lineage, new sha256.
- **The stand-in test harness is untouched.** Only the 7.3.3 builds have stand-ins; the engine's write path is exercised against those. Live-process runs on 7.5.x go through the same `OpenProcess`/`VirtualProtectEx`/`WriteProcessMemory`/`FlushInstructionCache` sequence as any stand-in apply, with the same thread-suspend-and-check preamble.

---

ReaTeam · ripwned · <https://t.me/ripwned>

Lab and research context. Client-side analysis of a build run on my own machine. The server-side rule was observed and is left standing.
