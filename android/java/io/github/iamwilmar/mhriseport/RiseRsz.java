package io.github.iamwilmar.mhriseport;

import java.nio.ByteBuffer;
import java.util.Map;

// The RSZ data inside .pfb, .user, .scn and .rcol files names each object's class by a type hash and a CRC of the
// class layout. The game won't build an object whose CRC isn't its own: a weapon prefab from a PC mod with a stale CRC
// leaves the game waiting for the weapon forever (stuck when equipping it, or black after Continue on the title
// screen). When the layout is the same, taking the Switch game's CRC for that type is all the fix there is.
final class RiseRsz {
    private static final int MAGIC = 0x005a5352;  // "RSZ\0"

    private interface Visit {
        void instance(ByteBuffer b, int at, int type, int crc);
    }

    private static void each(byte[] data, Visit visit) {
        ByteBuffer b = RisePak.le(data);
        for (int i = 0; i + 48 <= data.length; i += 4) {
            if (b.getInt(i) != MAGIC)
                continue;
            int version = b.getInt(i + 4), count = b.getInt(i + 12);
            long instances = b.getLong(i + 24), payload = b.getLong(i + 32);
            if (version <= 0 || version > 64 || count <= 0 || instances < 48 || payload < instances
                || i + instances + 8L * count > data.length)
                continue;
            for (int k = 0; k < count; k++) {
                int at = (int) (i + instances + 8L * k);
                visit.instance(b, at, b.getInt(at), b.getInt(at + 4));
            }
        }
    }

    // The type -> CRC pairs a Switch file uses (ones already known are kept).
    static void collect(byte[] data, Map<Integer, Integer> crcs) {
        each(data, (b, at, type, crc) -> {
            if (type != 0)
                crcs.putIfAbsent(type, crc);
        });
    }

    // The types a file's objects have.
    static void types(byte[] data, java.util.Set<Integer> out) {
        each(data, (b, at, type, crc) -> {
            if (type != 0)
                out.add(type);
        });
    }

    // Puts the Switch CRC on every object of a known type that has another one. Returns how many it changed.
    static int update(byte[] data, Map<Integer, Integer> crcs) {
        int[] changed = {0};
        each(data, (b, at, type, crc) -> {
            Integer own = crcs.get(type);
            if (type != 0 && own != null && own != crc) {
                b.putInt(at + 4, own);
                changed[0]++;
            }
        });
        return changed[0];
    }
}
