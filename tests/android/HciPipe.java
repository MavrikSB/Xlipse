// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.*;
import java.util.Arrays;

public final class HciPipe {
    static void emit(int direction,byte[] p) throws IOException {
        System.out.write(direction);
        System.out.write(p);
        System.out.flush();
    }
    public static void main(String[] args) throws IOException {
        DataInputStream in=new DataInputStream(System.in);
        HciTransport link=new HciTransport(p -> emit(1,p),p -> emit(0,p));
        HciTransport.Decoder events=new HciTransport.Decoder(4), acl=new HciTransport.Decoder(2);
        for(int side;(side=in.read())>=0;) {
            byte[] frame=HciTransport.read(in);
            if(side==0) link.fromGuest(frame);
            else {
                HciTransport.Decoder decoder=frame[0]==4?events:acl;
                for(int i=1;i<frame.length;) {
                    int end=Math.min(frame.length,i+Math.min(i,13));
                    decoder.feed(Arrays.copyOfRange(frame,i,end),end-i,link::fromDevice);
                    i=end;
                }
            }
        }
    }
}
