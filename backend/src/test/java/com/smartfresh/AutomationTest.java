package com.smartfresh;
import com.fasterxml.jackson.databind.*;
import org.junit.jupiter.api.Test;
import org.springframework.beans.factory.annotation.Autowired;
import org.springframework.boot.test.context.SpringBootTest;
import org.springframework.boot.test.autoconfigure.web.servlet.AutoConfigureMockMvc;
import org.springframework.test.web.servlet.MockMvc;
import java.util.Map;
import java.time.*;
import static org.junit.jupiter.api.Assertions.*;
import static org.springframework.test.web.servlet.request.MockMvcRequestBuilders.*;
import static org.springframework.test.web.servlet.result.MockMvcResultMatchers.*;
@SpringBootTest(properties={"spring.datasource.url=jdbc:h2:mem:sf_auto;MODE=MySQL;DATABASE_TO_LOWER=TRUE;DB_CLOSE_DELAY=-1","spring.datasource.username=sa","spring.datasource.password=","smartfresh.simulation=false","smartfresh.device-user=auto@example.test","smartfresh.device-key=test-auto-secret"})
@AutoConfigureMockMvc
class AutomationTest {
 @Autowired MockMvc mvc; @Autowired ObjectMapper json;
 final String key="test-auto-secret";
 JsonNode postJson(String path,String header,String value,Object body)throws Exception{return json.readTree(mvc.perform(post(path).header(header,value).contentType("application/json").content(json.writeValueAsString(body))).andExpect(status().isOk()).andReturn().getResponse().getContentAsString());}
 JsonNode device(String path,Object body)throws Exception{return postJson("/api/device/"+path,"X-Device-Key",key,body);}
 @Test void automationWorkflow()throws Exception{
   String auth="Bearer "+postJson("/api/auth/register","X-Test","1",Map.of("email","auto@example.test","name","Automation","password","test-password")).path("token").asText();
   var status=Map.of("busy",false,"fault",false,"stop_seen",false,"local_stop",false);
   device("control",status);
   String job=postJson("/api/hardware/action","Authorization",auth,Map.of("slot",1,"action","tare","confirmed",true)).path("id").asText();
   assertEquals(job,device("control",status).path("job").path("id").asText());
   assertTrue(device("control",status).path("job").isNull()); // no replay
   device("hardware-result",Map.of("id",job,"success",true,"detail","Tare saved"));
   device("hardware-result",Map.of("id",job,"success",true,"detail","Tare saved")); // idempotent ack
   var state=json.readTree(mvc.perform(get("/api/state").header("Authorization",auth)).andExpect(status().isOk()).andReturn().getResponse().getContentAsString());
   long container=state.path("containers").get(0).path("id").asLong();LocalDate today=LocalDate.now(ZoneId.of("Asia/Colombo"));
   long food=postJson("/api/food","Authorization",auth,Map.of("name","Rice","category","Grains","container_id",container,"purchase_date",today.toString(),"expiry_date",today.plusDays(1).toString(),"initial_g",500,"low_g",50)).path("id").asLong();
   assertTrue(device("weight",Map.of("slot",1,"grams",350,"stable",true,"verify_only",true)).path("stock_mismatch").asBoolean());
   mvc.perform(get("/api/state").header("Authorization",auth)).andExpect(jsonPath("$.foods[0].current_g").value(500.0));
   assertTrue(device("weight",Map.of("slot",1,"grams",500,"stable",true,"verify_only",true)).path("verified").asBoolean());
   long cmd=postJson("/api/dispense","Authorization",auth,Map.of("food_id",food,"grams",10)).path("id").asLong();
   assertTrue(device("claim/1",Map.of("expected_id","0")).path("command").isNull());
   assertEquals(cmd,device("claim/1",Map.of("expected_id",Long.toString(cmd))).path("command").path("id").asLong());
   assertTrue(device("permit/"+cmd,Map.of()).path("allow").asBoolean());
   postJson("/api/hardware/stop","Authorization",auth,Map.of());
   assertFalse(device("permit/"+cmd,Map.of()).path("allow").asBoolean());
   device("complete/"+cmd,Map.of("actual_g",3,"success",false));
   assertTrue(device("control",Map.of("busy",false,"fault",false,"stop_seen",true)).path("stop").asBoolean());
   postJson("/api/hardware/reset-stop","Authorization",auth,Map.of());
   assertFalse(device("control",status).path("stop").asBoolean());
 }
}
