package org.pocketxr;

import android.os.ParcelFileDescriptor;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructTimeval;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicLong;

/** A bounded, private Binder-transferred PCM pipe from playback capture to the game. */
final class AudioBridge {
    private static String game;
    private static int uid = -1;
    private static Writer current;
    private static final AtomicLong dropped = new AtomicLong();
    private AudioBridge() {}
    private static final class Writer {
        final ParcelFileDescriptor descriptor;
        final ArrayDeque<byte[]> queue = new ArrayDeque<>();
        final Thread thread;
        volatile boolean running = true;
        Writer(ParcelFileDescriptor value) throws Exception {
            descriptor = value;
            Os.setsockoptTimeval(value.getFileDescriptor(), OsConstants.SOL_SOCKET, OsConstants.SO_SNDTIMEO, StructTimeval.fromMillis(100));
            Os.setsockoptInt(value.getFileDescriptor(), OsConstants.SOL_SOCKET, OsConstants.SO_SNDBUF, 4096);
            thread = new Thread(() -> {
                try (OutputStream output = new ParcelFileDescriptor.AutoCloseOutputStream(descriptor)) {
                    while (running) {
                        byte[] block;
                        synchronized (queue) {
                            while (running && queue.isEmpty()) queue.wait();
                            if (!running) break;
                            block = queue.removeFirst();
                        }
                        output.write(block);
                    }
                } catch (Exception ignored) { /* A closed or slow game releases this endpoint. */ }
                finally { running = false; }
            }, "PocketXRAudioPipe");
            thread.start();
        }
        void submit(byte[] block) {
            synchronized (queue) {
                if (!running) return;
                while (queue.size() >= 4) { queue.removeFirst(); dropped.incrementAndGet(); }
                queue.addLast(block); queue.notifyAll();
            }
        }
        void close() {
            running = false;
            synchronized (queue) { queue.clear(); queue.notifyAll(); }
            try { Os.shutdown(descriptor.getFileDescriptor(), OsConstants.SHUT_RDWR); } catch (Exception ignored) {}
            try { thread.join(1000); } catch (InterruptedException error) { Thread.currentThread().interrupt(); }
        }
    }
    static synchronized String target() { return game; }
    static synchronized void setTarget(String target,int targetUid) {
        if (target != null) dropped.set(0);
        game = target;
        uid = targetUid;
        if (current != null) { current.close(); current = null; }
    }
    static synchronized ParcelFileDescriptor receiver(String caller, int callerUid) throws Exception {
        if (game == null || !game.equals(caller) || uid != callerUid) return null;
        if (current != null) current.close();
        ParcelFileDescriptor[] pair = ParcelFileDescriptor.createReliableSocketPair();
        try { current = new Writer(pair[1]); return pair[0]; }
        catch (Exception error) { pair[0].close(); pair[1].close(); throw error; }
    }
    static synchronized void submit(byte[] block, int size) {
        if (game == null || current == null || !current.running || size <= 0 || size > 3840 || size % 4 != 0) return;
        current.submit(Arrays.copyOf(block, size));
    }
    static long droppedPackets() { return dropped.get(); }
    static boolean selfTest() throws Exception {
        ParcelFileDescriptor[] pair = ParcelFileDescriptor.createReliableSocketPair();
        Os.setsockoptTimeval(pair[0].getFileDescriptor(), OsConstants.SOL_SOCKET, OsConstants.SO_RCVTIMEO, StructTimeval.fromMillis(2000));
        Writer writer = new Writer(pair[1]);
        byte[] expected = new byte[1920], received = new byte[1920];
        for (int i=0;i<expected.length;i++) expected[i]=(byte)(i*17);
        try (InputStream input = new ParcelFileDescriptor.AutoCloseInputStream(pair[0])) {
            writer.submit(expected);
            int position=0;
            while (position<received.length) {
                int count=input.read(received,position,received.length-position);
                if (count<=0) return false;
                position+=count;
            }
            return Arrays.equals(expected,received);
        } finally { writer.close(); }
    }
}
