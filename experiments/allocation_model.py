"""Independent node-ownership model; compare predictions with the C++ CSV.

This predicts object allocations, not runtime or host heap use. Radix nodes are
identified by (level, key prefix); ownership changes at publication boundaries.
"""
import argparse
import csv
import io
import subprocess
import sys


class Radix:
    def __init__(self, width):
        self.width = width
        self.branch_bytes = 32 + 8 * width
        self.leaf_bytes = 32 + 8 * ((width + 63) // 64) + 16 * width
        self.height = 0
        self.owners = {}
        self.fresh_branches = self.fresh_leaves = 0
        self.copied_branches = self.copied_leaves = 0

    def touch(self, level, prefix, transaction):
        key = level, prefix
        previous = self.owners.get(key)
        if previous == transaction:
            return
        self.owners[key] = transaction
        if level == 1:
            if previous is None:
                self.fresh_leaves += 1
            else:
                self.copied_leaves += 1
        elif previous is None:
            self.fresh_branches += 1
        else:
            self.copied_branches += 1

    def set(self, key, transaction):
        needed = 1
        while key >= self.width ** needed:
            needed += 1
        if self.height == 0:
            self.height = needed
        while self.height < needed:
            self.height += 1
            self.touch(self.height, 0, transaction)
        for level in range(self.height, 0, -1):
            self.touch(level, key // self.width ** level, transaction)

    @property
    def branches(self):
        return self.fresh_branches + self.copied_branches

    @property
    def leaves(self):
        return self.fresh_leaves + self.copied_leaves

    @property
    def bytes(self):
        return self.branches * self.branch_bytes + self.leaves * self.leaf_bytes


def predict(width, count, batch, radix_width):
    radix = Radix(radix_width)
    branches = {}
    next_id = 4

    def reserve(number):
        nonlocal next_id
        first = next_id
        next_id += number
        return first

    def create_branch(identity, level, transaction, previous=None):
        first = reserve(width)
        children = list(range(first, first + width))
        if previous is not None:
            children[0] = previous
        branches[identity] = level, children
        radix.set(identity, transaction)

    root = None
    height = 1
    capacity = width
    for ordinal in range(count):
        transaction = ordinal // batch + 1
        if root is None:
            root = reserve(1)
            create_branch(root, height, transaction)
        if ordinal == capacity:
            previous = root
            root = reserve(1)
            height += 1
            capacity *= width
            create_branch(root, height, transaction, previous)
        identity, remaining, span = root, ordinal, capacity
        for level in range(height, 0, -1):
            span //= width
            child = branches[identity][1][remaining // span]
            remaining %= span
            if level == 1:
                radix.set(child, transaction)
            else:
                if child not in branches:
                    create_branch(child, level - 1, transaction)
                identity = child
        for metadata in (1, 2, 3):
            radix.set(metadata, transaction)
    grow_bytes = (8 + 8 * width) * len(branches)
    common = ((count + batch - 1) // batch) * radix.leaf_bytes
    return {
        'grow_width': width, 'appends': count, 'batch': batch,
        'radix_branch_bytes': radix.branch_bytes, 'radix_leaf_bytes': radix.leaf_bytes,
        'radix_branches_allocated': radix.branches,
        'radix_leaves_allocated': radix.leaves,
        'grow_branch_bytes': 8 + 8 * width,
        'grow_branches_allocated': len(branches),
        'total_object_bytes': radix.bytes + grow_bytes,
        'metadata_baseline_bytes': common,
        'incremental_object_bytes': radix.bytes + grow_bytes - common,
        'radix_fresh_nodes': radix.fresh_branches + radix.fresh_leaves,
        'radix_copied_nodes': radix.copied_branches + radix.copied_leaves,
        'final_reachable_object_bytes': (
            radix.fresh_branches * radix.branch_bytes
            + radix.fresh_leaves * radix.leaf_bytes + grow_bytes),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--appends', type=int, default=65536)
    parser.add_argument('--radix-width', type=int, choices=(8, 64), default=64,
                        help='Fanout to model')
    parser.add_argument('--check', help='Check every completed row of the real C++ CSV')
    parser.add_argument('--check-executable', help='Run the small C++ case and check its CSV')
    args = parser.parse_args()
    if args.appends < 1:
        parser.error('--appends must be positive')
    if args.check or args.check_executable:
        if args.check_executable:
            result = subprocess.run([args.check_executable, '--small'], check=True,
                                    capture_output=True, text=True)
            rows = list(csv.DictReader(io.StringIO(result.stdout)))
        else:
            with open(args.check, encoding='utf-8-sig', newline='') as stream:
                rows = list(csv.DictReader(stream))
        if not rows:
            raise AssertionError('No C++ measurements supplied')
        for row in rows:
            expected = predict(int(row['grow_width']), int(row['appends']),
                               int(row['batch']), args.radix_width)
            for field, actual in row.items():
                if int(actual) != expected[field]:
                    raise AssertionError((field, actual, expected[field], row))
        print(f'{len(rows)} completed C++ cases agree exactly with the ownership model')
    else:
        rows = [predict(width, args.appends, batch, args.radix_width)
                for batch in (1, 64) for width in (2, 16, 64, 256)]
        writer = csv.DictWriter(sys.stdout, fieldnames=rows[0], lineterminator='\n')
        writer.writeheader()
        writer.writerows(rows)


if __name__ == '__main__':
    main()
