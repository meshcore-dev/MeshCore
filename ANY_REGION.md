# The `any` region fallback

## Why use it?

Region scopes let repeater owners decide which scoped floods to forward.
Deploying scopes can stall when clients wait for repeaters to recognize their
scope and repeater owners wait for clients to use it. With `any` enabled,
upgraded repeaters can carry newly scoped traffic while owners gradually add
explicit rules. Once the intended routes work with explicit rules, owners can
close the fallback at their own pace.

## What the repeater forwards

| Incoming flood | Policy |
| --- | --- |
| Unscoped | The `*` wildcard policy applies. |
| Matches a configured region | Explicit region rules apply. If every matching region denies flooding, the packet is blocked. |
| Scoped, with no matching configured region | The `any` policy applies. Flooding is allowed by default. |

Other forwarding checks still apply. `any` has no transport key and the
repeater preserves the original transport scope when relaying a packet.
Existing clients can keep using their normal regions.

## Rollout and CLI usage

1. Upgrade the repeaters along the paths you want to use. On each upgraded
   repeater, run `region get any` and look for `F`, which means flooding is
   allowed. If needed, run `region allowf any` and `region save`. During a
   mixed rollout, older repeaters may still drop scopes they do not recognize.
2. Have a few clients use the intended region and verify that messages reach
   their destinations. For example, if your group uses `#local`, select
   `#local` in the client. The repeater preserves the packet's original scope.
   If your client lists `any`, leave it unselected. It is a receive-side policy
   with no transport key.
3. Add explicit rules as repeater owners settle on the scopes they want to
   carry. For example, `region put #local` adds or updates the rule and enables
   flooding for that region. Use `region allowf #local` or `region denyf #local`
   to change that policy, then run `region save` to retain it across reboots.
4. Once your repeaters have explicit rules for the scopes they should forward,
   you can require a configured scope for scoped floods. Run `region denyf any`
   followed by `region save`. To reopen the fallback, run `region allowf any`
   and `region save` again.

The repeater's configured outbound default region is a separate setting.

## Upgrading from an older fork build

The fallback policy is stored in `/bbn-any-region.json`. Your upstream region
table and home and default regions still live in `/regions2`.
If you previously set `region denyf any` on a build that stored the policy in
`/regions2`, reapply the command and run `region save` after upgrading.
