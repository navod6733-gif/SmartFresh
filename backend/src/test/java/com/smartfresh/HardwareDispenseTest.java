package com.smartfresh;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import org.junit.jupiter.api.Test;
import org.springframework.beans.factory.annotation.Autowired;
import org.springframework.boot.test.context.SpringBootTest;
import org.springframework.boot.test.autoconfigure.web.servlet.AutoConfigureMockMvc;
import org.springframework.test.web.servlet.MockMvc;
import java.time.LocalDate;
import java.time.ZoneId;
import java.util.Map;
import static org.springframework.test.web.servlet.request.MockMvcRequestBuilders.*;
import static org.springframework.test.web.servlet.result.MockMvcResultMatchers.*;

@SpringBootTest(properties={"spring.datasource.url=jdbc:h2:mem:sf_servo_test;MODE=MySQL;DATABASE_TO_LOWER=TRUE;DB_CLOSE_DELAY=-1","spring.datasource.username=sa","spring.datasource.password=","smartfresh.simulation=false","smartfresh.device-user=hardware@example.test","smartfresh.device-key=test-device-secret"})
@AutoConfigureMockMvc
class HardwareDispenseTest {
 @Autowired MockMvc mvc; @Autowired ObjectMapper json;
 private static final String KEY="test-device-secret";
 JsonNode send(String path,String header,String token,Object body) throws Exception {
   return json.readTree(mvc.perform(post(path).header(header,token).contentType("application/json").content(json.writeValueAsString(body))).andExpect(status().isOk()).andReturn().getResponse().getContentAsString());
 }
 JsonNode state(String auth)throws Exception{return json.readTree(mvc.perform(get("/api/state").header("Authorization",auth)).andExpect(status().isOk()).andReturn().getResponse().getContentAsString());}
 @Test void threeSlotsAndDuplicateCompletionAndRecovery()throws Exception{
   String auth="Bearer "+send("/api/auth/register","X-Test","yes",Map.of("name","Test hardware","email","hardware@example.test","password","test-pass-123")).path("token").asText();
   var containers=state(auth).path("containers");var today=LocalDate.now(ZoneId.of("Asia/Colombo"));
   for(int i=0;i<3;i++){
     long container=containers.get(i).path("id").asLong();
     long food=send("/api/food","Authorization",auth,Map.of("name","Rice "+i,"category","Grains","container_id",container,"purchase_date",today.toString(),"expiry_date",today.plusDays(1).toString(),"initial_g",500,"low_g",50)).path("id").asLong();
     long cmd=send("/api/dispense","Authorization",auth,Map.of("food_id",food,"grams",25)).path("id").asLong();
     int slot=i+1,wrong=slot%3+1;
     mvc.perform(post("/api/dispense").header("Authorization",auth).contentType("application/json").content(json.writeValueAsString(Map.of("food_id",food,"grams",25)))).andExpect(status().isConflict());
     mvc.perform(post("/api/device/claim/"+wrong).header("X-Device-Key",KEY).contentType("application/json").content("{}")).andExpect(status().isOk()).andExpect(jsonPath("$.command").doesNotExist());
     var claimed=send("/api/device/claim/"+slot,"X-Device-Key",KEY,Map.of()).path("command");
     org.junit.jupiter.api.Assertions.assertEquals(cmd,claimed.path("id").asLong());
     mvc.perform(post("/api/device/claim/"+slot).header("X-Device-Key",KEY).contentType("application/json").content("{}")).andExpect(status().isOk()).andExpect(jsonPath("$.blocked").value(true));
     if(i<2){
       send("/api/device/complete/"+cmd,"X-Device-Key",KEY,Map.of("actual_g",25,"success",true));
       mvc.perform(post("/api/device/complete/"+cmd).header("X-Device-Key",KEY).contentType("application/json").content("{\"actual_g\":25,\"success\":true}")).andExpect(status().isOk()).andExpect(jsonPath("$.duplicate").value(true));
     }else{
       send("/api/dispense/"+cmd+"/reconcile","Authorization",auth,Map.of("remaining_g",475,"hardware_stopped",true));
     }
     for(var row:state(auth).path("foods"))if(row.path("id").asLong()==food)org.junit.jupiter.api.Assertions.assertEquals(475.0,row.path("current_g").asDouble(),0.001);
   }
 }
}
