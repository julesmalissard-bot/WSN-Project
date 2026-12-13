# WSN-Project

WSN-Based Indoor Tracking & Proximity Analysis System 

1. Executive Summary & Objectives 
Indoor localization and proximity tracking are key capabilities for modern smart environments, public safety, and infrastructure management.
While GPS is effective outdoors, it fails indoors due to signal attenuation.  
This project proposes an Indoor Tracking and Proximity Analysis System based on a Wireless Sensor Network (WSN) using the Cookie platform. By monitoring the 

Received Signal Strength Indicator (RSSI) of mobile devices or tags moving through different sectors of a building, the system enables:  

      1. Real-time indoor location tracking of personnel or assets.  

      2. Contact tracing and proximity history, identifying which nodes or users shared 
         the same physical area within a given timeframe (useful for health contact 
         tracing or security investigation).  

      3. Zone occupancy and crowd anomaly detection, flagging unusual gatherings in restricted areas. 

2. System Architecture & Technical Implementation 

The proposed system adopts a multi-layer architecture integrating hardware nodes, border routers, and application-level IoT services. 

      A. Hardware Infrastructure 

          • Fixed Anchor Nodes (Cookie Platform): Deployed at key stationary locations (e.g., Sector 1, Sector 2). They act as receivers measuring signal                      strengths (RSSI) from nearby broadcasting tags.  

          • Mobile Nodes: Cookie nodes carried by users/assets acting as beacons.  

          • Central Gateway: A Raspberry Pi acting as a 6LoWPAN Border Router connected to the anchor network.  

B. Networking & Communication Protocol 

       • Physical & MAC Layer: IEEE 802.15.4 / 6LoWPAN mesh protocol for lightweight, low-power IPv6 connectivity across the mote topology.  

       • Transport & Messaging: MQTT protocol via Mosquitto Broker running on the Raspberry Pi gateway to publish time-stamped RSSI readings from each sector.  

C. Software & Processing Framework 

        • Data Processing: A Node-RED service collects payload streams (raspberry/cookie/rssi) from the Mosquitto broker.  

        • Localization Algorithm: A zone-based proximity model (or tri-lateration approximation) maps each mobile node to its most likely sector based on 
          smoothed RSSI averages.  

        • Historical Database & Dashboard: Node-RED logs time-stamped location events to allow correlation queries (e.g., "Which nodes were within Sector 2 
between 14:00 and 14:30?") and visualizes real-time positions on a map UI.  

3. Work Plan & Deliverables 

      1. Phase 1 (Setup & Topology): Flash Cookie nodes with 6LoWPAN firmware, establish border router connectivity with the Raspberry Pi (tunslip).  

      2. Phase 2 (Signal Processing & MQTT): Implement RSSI extraction and format MQTT JSON payloads sent to the Mosquitto broker.  

      3. Phase 3 (Dashboard & Analytics): Build the Node-RED flow for real-time  tracking, proximity correlation, and contact history visualization.  

      4. Phase 4 (Testing & Demo): Validate detection accuracy with a 3-node indoor setup in the CEI laboratory.
