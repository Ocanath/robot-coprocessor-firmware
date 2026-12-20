# Coprocessor Firmware: Motion Unit

This project creates boilerplate, vendorable code with all the hardware interfaces necessary for the STM32G4 on the motion coprocessor.

## Routing

By default, the firmware implements a dead nuts simple 'routing' policy. It has a data link to the EPS32 via `UART2`. This UART has a FIFO buffer which is drained and inspected for COBS packets. If a valid packet is found, its address is inspected. If the address is known to be associated with one interface, it is re-encoded and dispatched on that interface.

## Backpressure

**DISCLAIMER:** this depends on unimplemented functionality for the STM32 DMA dependency.

The problem with this routing strategy is that backpressure is required for it to function properly. Specifically, outoging writes have to be sent in order. Because dartt writes don't have an associated reply (by default) it's common to see a write followed immedately by a read request. If you write is going out on the wire a *second time* you can issue a new, forwarded read request while that first write is on the wire. If you don't have an outgoing FIFO, that's a collision.

The exact strategy of how to create outgoing/interface specific FIFOs is undecided. 

The most elegant strategy in concept: turn the TX DMA into a ring buffer, the dual of the RX DMA ring buffer.
Unfortunately, the DMA hardware isn't set up to enforce proper ring buffer consumption automatically. So you effectively 
must have some kind of message queue.
